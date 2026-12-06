#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <atomic>

// These filename/range/queue rules are shared with the host regression tests.
namespace SdSurveyProtocol {
// Validated RAWX GPS week/time-of-week, in saved-file order. At the configured
// 1 Hz rate, >1.5 s detects one missing epoch while tolerating clock jitter.
// Arrival/SD scheduling delays do not enter this calculation. A duplicate or
// backward timestamp starts the next comparison without inventing a gap.
class ObservationGapTracker {
 public:
  void reset() { _week = 0; _tow = 0; }
  uint32_t observe(uint16_t week, double tow) {
    const bool previous = _week != 0;
    const double seconds = (int32_t(week) - int32_t(_week)) * 604800.0 + tow - _tow;
    _week = week; _tow = tow;
    if (!previous || seconds <= 1.5) return 0;
    const double ms = seconds * 1000.0;
    return ms >= UINT32_MAX ? UINT32_MAX : uint32_t(ms + 0.5);
  }
 private:
  uint16_t _week = 0;
  double _tow = 0;
};

inline bool utcName(const char *s) {
  if (!s || strlen(s) != 15 || s[8] != '_') return false;
  for (unsigned i = 0; i < 15; ++i) if (i != 8 && !isdigit(static_cast<unsigned char>(s[i]))) return false;
  return strncmp(s, "2020", 4) >= 0 && strncmp(s, "2100", 4) < 0;
}
inline bool managedName(const char *s, bool report = false) {
  const size_t length = report ? 34 : 33;
  if (!s || strlen(s) != length || strncmp(s, "BASE_", 5) || s[20] != '_' ||
      strcmp(s + 29, report ? ".json" : ".ubx")) return false;
  char date[16]; memcpy(date, s + 5, 15); date[15] = 0;
  if (!utcName(date)) return false;
  for (unsigned i = 21; i < 29; ++i) if (!isxdigit(static_cast<unsigned char>(s[i]))) return false;
  return true;
}
inline bool duration(const char *s, uint32_t &seconds) {
  if (!s || !*s) return false;
  uint32_t tenths = 0; unsigned digits = 0;
  while (isdigit(static_cast<unsigned char>(*s))) {
    if (++digits > 2) return false;
    tenths = tenths * 10 + *s++ - '0';
  }
  if (!digits) return false;
  tenths *= 10;
  if (*s == '.') { ++s; if (!isdigit(static_cast<unsigned char>(*s))) return false; tenths += *s++ - '0'; }
  if (*s || tenths < 1 || tenths > 480) return false;
  seconds = tenths * 360; return true;
}
inline bool decimal(const char *first, const char *last, uint32_t &n) {
  if (first == last) return false;
  uint64_t value = 0;
  for (const char *p = first; p < last; ++p) {
    if (!isdigit(static_cast<unsigned char>(*p))) return false;
    value = value * 10 + *p - '0'; if (value > UINT32_MAX) return false;
  }
  n = static_cast<uint32_t>(value); return true;
}
// One RFC 9110 byte range, including suffix ranges. Multiple ranges are rejected.
inline bool range(const char *s, uint32_t size, uint32_t &first, uint32_t &last) {
  if (!size || strncmp(s, "bytes=", 6)) return false;
  s += 6; const char *dash = strchr(s, '-'); if (!dash) return false;
  const char *end = s + strlen(s);
  if (dash == s) {
    uint32_t suffix; if (!decimal(dash + 1, end, suffix) || !suffix) return false;
    first = suffix < size ? size - suffix : 0; last = size - 1; return true;
  }
  if (!decimal(s, dash, first) || first >= size) return false;
  if (dash + 1 == end) last = size - 1;
  else if (!decimal(dash + 1, end, last) || last < first) return false;
  if (last >= size) last = size - 1;
  return true;
}
// Keep retry behavior independently executable against a fault-injecting file.
// A failed/partial write must roll back before retry; otherwise duplicate bytes
// could be inserted into the raw observation stream.
template <class File, class Pause>
bool appendFrame(File &file, const uint8_t *frame, size_t length, uint32_t committed, uint32_t &retries, Pause pause) {
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    if (file.write(frame, length) == length) return true;
    ++retries;
    if (!file.truncate(committed) || !file.seekSet(committed)) return false;
    file.clearWriteError(); pause();
  }
  return false;
}
template <class File, class Pause>
bool syncFile(File &file, uint32_t &failures, Pause pause) {
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    if (file.sync()) return true;
    ++failures; file.clearWriteError(); pause();
  }
  return false;
}
// The temporary checkpoint has already been fully written and synced. Keep a
// recoverable old or new checkpoint across every possible interruption below.
template <class Store>
bool replaceCheckpoint(Store &store, const char *name, const char *temporary, const char *backup) {
  if (store.exists(backup) && !store.remove(backup)) return false;
  if (store.exists(name) && !store.rename(name, backup)) return false;
  if (!store.rename(temporary, name)) return false;
  if (store.exists(backup)) store.remove(backup);
  return true;
}
template <class Store>
bool removeRecording(Store &store, const char *raw, const char *report, const char *temporary, const char *backup) {
  if (!managedName(raw) || !managedName(report, true) || strncmp(raw, report, 29)) return false;
  // Raw data is removed last: an interrupted cleanup still has a recoverable
  // observation file, even if its summary needs rebuilding at the next boot.
  for (const char *name : {report, temporary, backup})
    if (store.exists(name) && !store.remove(name)) return false;
  return store.remove(raw);
}
template <class File, class Append>
bool readDiagnostic(File &file, uint32_t size, Append append) {
  if (size > 8192) return false;
  uint8_t block[256];
  while (size) {
    const size_t wanted = size < sizeof(block) ? size : sizeof(block);
    const int got = file.read(block, wanted);
    if (got <= 0 || size_t(got) > wanted) return false;
    append(block, size_t(got)); size -= got;
  }
  return true;
}
// Single producer (GNSS/main task), single consumer (SD worker). Publish only a
// complete UBX frame, so rejection or a queue backlog cannot corrupt the file.
class FrameQueue {
 public:
  void begin(uint8_t *bytes, uint32_t capacity) { _data = bytes; _capacity = capacity; reset(); }
  void reset() { _head = 0; _tail = 0; }
  uint32_t used() const {
    const uint32_t tail = _tail.load(std::memory_order_acquire), head = _head.load(std::memory_order_acquire);
    const uint32_t used = head - tail, capacity = _capacity.load();
    return used < capacity ? used : capacity;
  }
  uint32_t capacity() const { return _capacity; }
  bool push(uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t length, uint32_t reserve) {
    const uint32_t head = _head.load(std::memory_order_relaxed), tail = _tail.load(std::memory_order_acquire), capacity = _capacity.load();
    if (!_data || uint32_t(length) + 10 > capacity || head - tail + length + 10 + reserve > capacity) return false;
    uint32_t at = head; uint8_t a = 0, b = 0;
    auto put = [&](uint8_t v) { _data[at++ % capacity] = v; };
    auto check = [&](uint8_t v) { put(v); a += v; b += a; };
    put((length + 8) & 255); put((length + 8) >> 8);
    put(0xb5); put(0x62); check(cls); check(id); check(length & 255); check(length >> 8);
    for (uint16_t i = 0; i < length; ++i) check(payload[i]);
    put(a); put(b); _head.store(at, std::memory_order_release); return true;
  }
  size_t pop(uint8_t *out, size_t capacity) {
    const uint32_t tail = _tail.load(std::memory_order_relaxed), head = _head.load(std::memory_order_acquire), ringCapacity = _capacity.load();
    if (head == tail) return 0;
    const size_t n = _data[tail % ringCapacity] | size_t(_data[(tail + 1) % ringCapacity]) << 8;
    if (n > capacity || head - tail < n + 2) return 0;
    for (size_t i = 0; i < n; ++i) out[i] = _data[(tail + 2 + i) % ringCapacity];
    _tail.store(tail + n + 2, std::memory_order_release); return n;
  }
 private:
  uint8_t *_data = nullptr; std::atomic<uint32_t> _capacity{0};
  std::atomic<uint32_t> _head{0}, _tail{0};
};
}
