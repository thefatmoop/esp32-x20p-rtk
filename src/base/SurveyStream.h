#pragma once

#include <WebServer.h>
#include <WiFi.h>
#include <lwip/sockets.h>
#include <cerrno>
#include <memory>
#include <new>
#include "SurveyAssets.h"

// Single consumer, bounded RAM. Native downloads drain via a nonblocking socket;
// the legacy polling endpoint retains its IndexedDB acknowledgement protocol.
class SurveyStream
{
public:
  using Configure = bool (*)(bool);
  bool active() const { return _active; }
  bool busy() const { return _active || _needsDisable || _waiting || _streaming; }
  void fail(const char *reason) { if (_active || _waiting) { _active = _waiting = false; _error = reason; } }
  // Cumulative counts since raw logging was enabled. The UART parser already
  // rejects bad frames; isolated errors must not terminate a useful recording.
  void setReceiverErrors(uint32_t rejectedFrames, uint32_t uartErrors)
  { _rejectedFrames = rejectedFrames; _uartErrors = uartErrors; }

  void begin(WebServer &server, Configure configure, bool (*unavailable)() = nullptr)
  {
    _server = &server;
    _configure = configure;
    _downloads.begin();
    server.on("/survey", HTTP_GET, [this]() { _server->send_P(200, "text/html", kSurveyHtml); });
    server.on("/survey.js", HTTP_GET, [this]() { _server->send_P(200, "text/javascript", kSurveyJs); });
    server.on("/rinex.js", HTTP_GET, [this]() { _server->send_P(200, "text/javascript", kRinexJs); });
    server.on("/api/survey/start", HTTP_POST, [this, unavailable]() {
      if (unavailable && unavailable()) { _server->send(409, "text/plain", "SD maintenance is running; wait for it to finish."); return; }
      const String id = _server->arg("session");
      if (id.length() != 32) { _server->send(400, "text/plain", "Invalid session"); return; }
      for (size_t i = 0; i < id.length(); ++i)
        if (!isxdigit(id[i])) { _server->send(400, "text/plain", "Invalid session"); return; }
      if (id == _session)
      {
        _server->send((_active || _waiting) ? 200 : 409, "text/plain", (_active || _waiting) ? "Session already started" : "Session ended; start a new recording");
        return;
      }
      if (busy()) { _server->send(409, "text/plain", "Another recording is active"); return; }
      const String filename = _server->arg("filename");
      const bool native = _server->arg("download") == "1";
      if (native)
      {
        bool valid = filename.length() <= 96 && filename.endsWith(".ubx");
        for (size_t i = 0; i < filename.length(); ++i)
          valid = valid && (isalnum(filename[i]) || filename[i] == '_' || filename[i] == '-' || filename[i] == '.');
        if (!valid) { _server->send(400, "text/plain", "Invalid UBX filename"); return; }
      }
      if (!_ring)
      {
        // Allocate after Wi-Fi has started. Expand only with at least 64 KiB
        // of free heap remaining; retain the tested 32 KiB size otherwise.
        _capacity = ESP.getFreeHeap() >= 131072 && ESP.getMaxAllocHeap() >= 65536 ? 65536 : 32768;
        _ring.reset(new (std::nothrow) uint8_t[_capacity]);
        if (!_ring && _capacity == 65536) { _capacity = 32768; _ring.reset(new (std::nothrow) uint8_t[_capacity]); }
        if (!_ring) { _server->send(503, "text/plain", "Not enough memory for a recording buffer"); return; }
      }
      _session = id;
      _native = native;
      _resilient = !native && _server->arg("resilient") == "1";
      _filename = filename;
      _client.stop();
      _writeAt = _writeLength = _chunkBytes = 0;
      _head = _tail = _sent = 0;
      _epochs = _elapsed = 0;
      _rejectedFrames = _uartErrors = _droppedFrames = 0;
      _droppedEpochs = _bufferPeak = _longestStall = 0;
      _blocked = false;
      _error = "";
      _active = false; // Configuration/baud-transition bytes are not recording data.
      _lastPoll = _lastRaw = millis();
      // Do not collect anything until the browser actually opens its download.
      if (_native) { _waiting = true; _server->send(200, "text/plain", "Waiting for download"); return; }
      _needsDisable = true; // Also clean up a partially acknowledged start.
      if (!_configure(true))
      {
        _error = "Receiver did not acknowledge raw logging configuration";
        _server->send(503, "text/plain", _error);
        return;
      }
      _active = true;
      _started = _lastPoll = _lastRaw = millis();
      _server->send(200, "text/plain", "Recording");
    });
    server.on("/api/survey/stop", HTTP_POST, [this]() {
      if (!authorized()) return;
      _active = _waiting = false;
      _server->send(200, "text/plain", "Stopped; drain remaining data");
    });
    server.on("/api/survey/abort", HTTP_POST, [this]() {
      if (!authorized()) return;
      if (!_native) { _server->send(409, "text/plain", "Not a native download"); return; }
      _active = _waiting = false;
      closeDownload("Download abandoned by user; queued data was not saved");
      _server->send(200, "text/plain", _error);
    });
    server.on("/api/survey/status", HTTP_GET, [this]() {
      _server->sendHeader("Cache-Control", "no-store");
      _server->sendHeader("X-Survey-Session", _session);
      _server->sendHeader("X-Survey-Filename", _filename);
      _server->sendHeader("X-Survey-Download", _native ? "1" : "0");
      _server->sendHeader("X-Survey-Resilient", _resilient ? "1" : "0");
      _server->sendHeader("X-Survey-Active", _active ? "1" : "0");
      _server->sendHeader("X-Survey-Busy", busy() ? "1" : "0");
      _server->sendHeader("X-Survey-Waiting", _waiting ? "1" : "0");
      _server->sendHeader("X-Survey-Bytes", String(_tail));
      _server->sendHeader("X-Survey-Epochs", String(_epochs));
      _server->sendHeader("X-Survey-Elapsed", String(_elapsed / 1000));
      _server->sendHeader("X-Survey-Rejected-Frames", String(_rejectedFrames));
      _server->sendHeader("X-Survey-Uart-Errors", String(_uartErrors));
      _server->sendHeader("X-Survey-Dropped-Frames", String(_droppedFrames));
      _server->sendHeader("X-Survey-Dropped-Epochs", String(_droppedEpochs));
      _server->sendHeader("X-Survey-Buffer-Capacity", String(_capacity));
      _server->sendHeader("X-Survey-Buffered-Bytes", String(_head - _tail));
      _server->sendHeader("X-Survey-Buffer-Peak", String(_bufferPeak));
      _server->sendHeader("X-Survey-Stall-Seconds", String(stalledMs() / 1000));
      _server->sendHeader("X-Survey-Max-Stall-Ms", String(max(_longestStall, stalledMs())));
      _server->sendHeader("X-Survey-Free-Heap", String(ESP.getFreeHeap()));
      _server->sendHeader("X-Survey-Min-Free-Heap", String(ESP.getMinFreeHeap()));
      _server->sendHeader("X-Survey-Largest-Heap-Block", String(ESP.getMaxAllocHeap()));
      _server->send(200, "text/plain", _error);
    });
    server.on("/api/survey/data", HTTP_GET, [this]() {
      if (!authorized()) return;
      if (_native) { _server->send(409, "text/plain", "This session uses a native download"); return; }
      const String value = _server->arg("offset");
      char *end = nullptr;
      const uint32_t offset = strtoul(value.c_str(), &end, 10);
      if (!value.length() || *end || offset < _tail || offset > _sent)
      { _server->send(409, "text/plain", "Invalid acknowledgement offset"); return; }
      _lastPoll = millis();
      _tail = offset;
      const uint32_t available = _head - _tail;
      // Short acknowledged replies remain retryable if a connection breaks,
      // and avoid queuing a large blocking write while UART data arrives.
      const size_t length = min(static_cast<size_t>(available), _resilient ? size_t(2048) : sizeof(_response));
      for (size_t i = 0; i < length; ++i) _response[i] = _ring[(_tail + i) % _capacity];
      _sent = max(_sent, _tail + static_cast<uint32_t>(length));
      _server->sendHeader("Cache-Control", "no-store");
      _server->sendHeader("X-Survey-Session", _session);
      _server->sendHeader("X-Survey-Next", String(_tail + length));
      _server->sendHeader("X-Survey-Active", _active ? "1" : "0");
      _server->sendHeader("X-Survey-Error", _error);
      _server->setContentLength(length);
      _server->send(200, "application/octet-stream", "");
      if (length) _server->sendContent(reinterpret_cast<const char *>(_response), length);
    });
  }

  void service()
  {
    serviceDownload();
    if (_waiting && millis() - _lastPoll > 60000) fail("Download did not connect within 60 seconds; start again");
    if (_active && !_native && millis() - _lastPoll > (_resilient ? 120000u : 15000u))
      fail(_resilient ? "Browser recorder unreachable for more than 120 seconds; saved and buffered data remain available" : "Browser disconnected for more than 15 seconds");
    if (_active && millis() - _lastRaw > 10000) fail("No RAWX measurements for 10 seconds");
    if (!_active && _needsDisable)
    {
      if (!_configure(false))
      {
        if (_error.length()) _error += "; ";
        _error += "Receiver restore not acknowledged; automatic recovery will retry";
      }
      _needsDisable = false;
    }
  }

  void message(uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t length)
  {
    if (!_active || !((cls == 2 && (id == 0x15 || id == 0x13)) || (cls == 1 && id == 7))) return;
    const bool raw = cls == 2 && id == 0x15;
    if (raw) _lastRaw = millis(); // Receiver health is independent of Wi-Fi progress.
    // Keep one maximum-sized RAWX slot available before dropping navigation
    // messages; observation epochs have priority during a transfer backlog.
    const size_t limit = (_native || _resilient) && !raw ? _capacity - 8192 : _capacity;
    if (_head - _tail + length + 8 > limit)
    {
      // Preserve queued bytes, including a partially sent HTTP chunk. Drop only
      // whole incoming messages and resume as soon as the download catches up.
      if (_native || _resilient) { ++_droppedFrames; if (raw) ++_droppedEpochs; }
      else fail("Wi-Fi buffer filled; recording stopped to prevent silent data loss");
      return;
    }
    if (raw) { ++_epochs; _elapsed = _lastRaw - _started; }
    uint8_t a = 0, b = 0;
    auto put = [this](uint8_t value) { _ring[_head++ % _capacity] = value; };
    auto checked = [&](uint8_t value) { put(value); a += value; b += a; };
    put(0xB5); put(0x62);
    checked(cls); checked(id); checked(length & 255); checked(length >> 8);
    for (uint16_t i = 0; i < length; ++i) checked(payload[i]);
    put(a); put(b);
    _bufferPeak = max(_bufferPeak, _head - _tail);
  }

private:
  uint32_t stalledMs() const { return _blocked ? millis() - _blockedAt : 0; }
  void closeDownload(const char *reason = nullptr)
  {
    if (reason)
    {
      fail(reason);
      if (!_error.length()) _error = reason;
    }
    _client.stop();
    _longestStall = max(_longestStall, stalledMs());
    _blocked = false;
    _streaming = false;
    _ending = false;
    _writeAt = _writeLength = _chunkBytes = 0;
  }

  void serviceDownload()
  {
    if (!_client.connected())
    {
      if (_streaming) closeDownload("Download disconnected; unsent observations cannot be recovered");
      _client = _downloads.available();
      if (!_client) return;
      _request = "";
      _ioMs = millis();
    }
    if (!_streaming)
    {
      // Bounded header parsing; the normal dashboard remains on port 80.
      for (unsigned i = 0; i < 256 && _client.available(); ++i)
      {
        _request += static_cast<char>(_client.read());
        if (_request.endsWith("\r\n\r\n")) break;
      }
      if (_request.length() > 2048 || millis() - _ioMs > 3000) { closeDownload(); return; }
      if (!_request.endsWith("\r\n\r\n")) return;
      // A completed/interrupted live stream cannot support retries or ranges.
      if (!_native || !_waiting || !_request.startsWith("GET /" + _session + " HTTP/1."))
      { closeDownload(); return; }
      _request.toLowerCase();
      if (_request.indexOf("\r\nrange:") >= 0) { closeDownload(); return; }
      _waiting = false;
      _needsDisable = true;
      if (!_configure(true)) { closeDownload("Receiver did not acknowledge raw logging configuration"); return; }
      _active = _streaming = true;
      _started = _lastRaw = _ioMs = millis();
      _writeLength = snprintf(reinterpret_cast<char *>(_response), sizeof(_response),
          "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
          "Content-Disposition: attachment; filename=\"%s\"\r\n"
          "Transfer-Encoding: chunked\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", _filename.c_str());
    }
    if (_writeAt < _writeLength)
    {
      // WiFiClient::write can wait seconds on a slow peer. One nonblocking
      // send per loop preserves GNSS reception and the independent Stop API.
      const int n = ::send(_client.fd(), _response + _writeAt, _writeLength - _writeAt, MSG_DONTWAIT);
      if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
      { closeDownload("Download socket failed; transfer interrupted"); return; }
      if (n <= 0)
      {
        // Backpressure is not a disconnect. Preserve this partial chunk for as
        // long as the connection survives, including after Finish is pressed.
        if (!_blocked) { _blocked = true; _blockedAt = millis(); }
        return;
      }
      _longestStall = max(_longestStall, stalledMs());
      _blocked = false;
      _writeAt += n;
      _ioMs = millis();
      if (_writeAt < _writeLength) return;
      _tail += _chunkBytes;
      _chunkBytes = 0;
      _writeAt = _writeLength = 0;
      if (_ending) { _ending = false; closeDownload(); return; }
    }
    if (_head != _tail)
    {
      _chunkBytes = min(static_cast<uint32_t>(sizeof(_response) - 16), _head - _tail);
      const int prefix = snprintf(reinterpret_cast<char *>(_response), 16, "%x\r\n", _chunkBytes);
      for (size_t i = 0; i < _chunkBytes; ++i) _response[prefix + i] = _ring[(_tail + i) % _capacity];
      _writeLength = prefix + _chunkBytes;
      _response[_writeLength++] = '\r'; _response[_writeLength++] = '\n';
    }
    else if (!_active && !_needsDisable)
    {
      memcpy(_response, "0\r\n\r\n", 5);
      _writeLength = 5;
      _ending = true;
    }
  }

  bool authorized()
  {
    if (_session.length() && _server->arg("session") == _session) return true;
    _server->send(409, "text/plain", "Session unavailable (receiver may have rebooted)");
    return false;
  }
  WebServer *_server = nullptr;
  Configure _configure = nullptr;
  String _session, _error;
  WiFiServer _downloads{81, 1};
  WiFiClient _client;
  String _request, _filename;
  bool _native = false, _resilient = false, _waiting = false, _streaming = false, _ending = false;
  uint16_t _writeAt = 0, _writeLength = 0, _chunkBytes = 0;
  uint32_t _ioMs = 0, _started = 0, _epochs = 0, _elapsed = 0;
  uint32_t _rejectedFrames = 0, _uartErrors = 0, _droppedFrames = 0;
  uint32_t _droppedEpochs = 0, _bufferPeak = 0, _blockedAt = 0, _longestStall = 0;
  bool _blocked = false;
  bool _active = false, _needsDisable = false;
  uint32_t _head = 0, _tail = 0, _sent = 0, _lastPoll = 0, _lastRaw = 0;
  std::unique_ptr<uint8_t[]> _ring;
  uint32_t _capacity = 0;
  uint8_t _response[8192] = {};
};
