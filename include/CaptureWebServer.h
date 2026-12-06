#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Gate Arduino's synchronous parser until a complete, bounded request is in
// the socket. This helper is also exercised by the native regression tests.
namespace CaptureHttp {
constexpr size_t kRequestLimit = 4096;
enum class Request { Waiting, Ready, Reject };
inline bool equal(const char *first, size_t length, const char *word) {
  if (length != strlen(word)) return false;
  for (size_t i = 0; i < length; ++i) {
    char c = first[i]; if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (c != word[i]) return false;
  }
  return true;
}
inline Request classify(const char *data, size_t length) {
  if (length > kRequestLimit) return Request::Reject;
  size_t headerEnd = 0;
  for (size_t i = 0; i + 3 < length; ++i)
    if (!memcmp(data + i, "\r\n\r\n", 4)) { headerEnd = i + 4; break; }
  if (!headerEnd) return length == kRequestLimit ? Request::Reject : Request::Waiting;
  for (size_t i = 0; i < headerEnd; ++i) {
    const unsigned char c = static_cast<unsigned char>(data[i]);
    if ((c < 32 && c != '\r' && c != '\n' && c != '\t') || c >= 127) return Request::Reject;
    if ((c == '\r' && (i + 1 >= headerEnd || data[i + 1] != '\n')) ||
        (c == '\n' && (!i || data[i - 1] != '\r'))) return Request::Reject;
  }
  size_t firstEnd = 0;
  while (firstEnd + 1 < headerEnd && memcmp(data + firstEnd, "\r\n", 2)) ++firstEnd;
  const bool get = firstEnd >= 4 && !memcmp(data, "GET ", 4);
  const bool post = firstEnd >= 5 && !memcmp(data, "POST ", 5);
  if ((!get && !post) || firstEnd < 14 || data[get ? 4 : 5] != '/' ||
      (memcmp(data + firstEnd - 9, " HTTP/1.0", 9) && memcmp(data + firstEnd - 9, " HTTP/1.1", 9))) return Request::Reject;
  bool haveLength = false, form = false; size_t bodyLength = 0;
  for (size_t at = firstEnd + 2; at + 2 < headerEnd;) {
    size_t end = at;
    while (end + 1 < headerEnd && memcmp(data + end, "\r\n", 2)) ++end;
    if (end == at) break;
    const char *colon = static_cast<const char *>(memchr(data + at, ':', end - at));
    if (!colon) return Request::Reject;
    const size_t keyLength = size_t(colon - data) - at;
    const char *value = colon + 1, *last = data + end;
    while (value < last && (*value == ' ' || *value == '\t')) ++value;
    while (last > value && (last[-1] == ' ' || last[-1] == '\t')) --last;
    if (equal(data + at, keyLength, "content-length")) {
      if (haveLength || value == last) return Request::Reject;
      haveLength = true;
      for (const char *p = value; p < last; ++p) {
        if (*p < '0' || *p > '9') return Request::Reject;
        bodyLength = bodyLength * 10 + size_t(*p - '0');
        if (bodyLength > kRequestLimit) return Request::Reject;
      }
    } else if (equal(data + at, keyLength, "transfer-encoding") || equal(data + at, keyLength, "expect")) return Request::Reject;
    else if (equal(data + at, keyLength, "content-type")) {
      const char *semi = static_cast<const char *>(memchr(value, ';', size_t(last - value)));
      const char *typeEnd = semi ? semi : last;
      while (typeEnd > value && (typeEnd[-1] == ' ' || typeEnd[-1] == '\t')) --typeEnd;
      form = equal(value, size_t(typeEnd - value), "application/x-www-form-urlencoded");
    }
    at = end + 2;
  }
  if ((get && bodyLength) || (post && (!haveLength || !form)) || headerEnd + bodyLength > kRequestLimit) return Request::Reject;
  if (length > headerEnd + bodyLength) return Request::Reject; // No pipelined requests during capture.
  return length == headerEnd + bodyLength ? Request::Ready : Request::Waiting;
}
} // namespace CaptureHttp

#if defined(ARDUINO)
#include <WebServer.h>
#include <lwip/sockets.h>
#include <errno.h>

// Used only by the base. Ordinary Arduino WebServer behavior remains available
// when idle (including OTA); capture requests and writes never wait on Wi-Fi.
class CaptureWebServer : public WebServer {
 public:
  using WebServer::WebServer;
  void setCaptureGuard(bool (*guard)()) { _captureGuard = guard; }
  void setCooperate(void (*cooperate)()) { _cooperate = cooperate; }
  void handleClient() {
    if (!guarded()) { WebServer::handleClient(); return; }
    if (_currentStatus == HC_NONE) {
      _currentClient = _server.available();
      if (!_currentClient) return;
      _currentStatus = HC_WAIT_READ; _statusChange = millis();
    }
    if (_currentStatus != HC_WAIT_READ || uint32_t(millis() - _statusChange) >= 1000) { discard(); return; }
    // Do not read through WiFiClient before peeking: its private receive buffer
    // would hide consumed socket bytes from this completeness check.
    const int count = ::recv(_currentClient.fd(), _peek, sizeof(_peek), MSG_PEEK | MSG_DONTWAIT);
    if (!count || (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) { discard(); return; }
    if (count < 0) { cooperate(); return; }
    const auto result = CaptureHttp::classify(_peek, size_t(count));
    if (result == CaptureHttp::Request::Waiting) { cooperate(); return; }
    if (result == CaptureHttp::Request::Reject) {
      const char response[] = "HTTP/1.1 409 Busy\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
      ::send(_currentClient.fd(), response, sizeof(response) - 1, MSG_DONTWAIT); discard(); return;
    }
    WebServer::handleClient();
  }
 protected:
  size_t _currentClientWrite(const char *data, size_t length) override {
    return guarded() ? writeBounded(data, length) : WebServer::_currentClientWrite(data, length);
  }
  size_t _currentClientWrite_P(PGM_P data, size_t length) override {
    // ESP32 flash is memory mapped; the socket can read this buffer directly.
    return guarded() ? writeBounded(data, length) : WebServer::_currentClientWrite_P(data, length);
  }
 private:
  bool (*_captureGuard)() = nullptr;
  void (*_cooperate)() = nullptr;
  char _peek[CaptureHttp::kRequestLimit + 1];
  bool guarded() const { return _captureGuard && _captureGuard(); }
  void cooperate() { if (_cooperate) _cooperate(); }
  void discard() {
    _currentClient.stop(); _currentClient = WiFiClient(); _currentStatus = HC_NONE;
    _currentUpload.reset(); _currentRaw.reset();
  }
  size_t writeBounded(const char *data, size_t length) {
    const uint32_t started = millis(); size_t written = 0;
    while (written < length && uint32_t(millis() - started) < 1000) {
      const int count = ::send(_currentClient.fd(), data + written, length - written, MSG_DONTWAIT);
      if (count > 0) written += size_t(count);
      else if (!count || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) break;
      cooperate();
      if (written < length) delay(1);
    }
    if (written != length) _currentClient.stop();
    return written;
  }
};
#endif
