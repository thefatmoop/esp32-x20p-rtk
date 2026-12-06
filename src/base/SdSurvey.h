#pragma once

#include "Dashboard.h"
#include "SdSurveyProtocol.h"
#define DISABLE_FS_H_WARNING
#include <SdFat.h>
#include <driver/gpio.h>
#include <esp_system.h>
#include <lwip/sockets.h>
#include <cerrno>
#include <memory>
#include <new>
#include <cmath>
#if !USE_LONG_FILE_NAMES
#error "SD survey recordings require SdFat long filename support."
#endif

// All SD and download work belongs to one persistent task. GNSS callbacks only
// enqueue complete validated frames; browser connections never control capture.
class SdSurvey {
 public:
  bool active() const { return _active.load(); }
  bool busy() const { return _phase.load() != Idle; }
  bool recordingBusy() const { return _recordingBusy.load(); }
  bool storageReady() const { return _storageReady.load(); }
  String storageMessage() { Lock lock(_mutex); return _sdMessage; }
  void fail(const char *reason) {
    if (active()) { setMessage(reason); _recoverWanted = true; }
  }
  void setReceiverErrors(uint32_t rejected, uint32_t uart) {
    _rejectedFrames = rejected; _uartErrors = uart;
  }

  void begin(WebServer &server, bool (*configure)(bool), bool (*getUtc)(char *, size_t), bool (*recover)()) {
    _server = &server; _configure = configure; _getUtc = getUtc; _recover = recover;
    _mutex = xSemaphoreCreateMutex();
    if (!_mutex) return;
    char token[33]; snprintf(token, sizeof(token), "%08lx%08lx%08lx%08lx", (unsigned long)esp_random(),
      (unsigned long)esp_random(), (unsigned long)esp_random(), (unsigned long)esp_random());
    _token = token;
    server.on("/api/survey/status", HTTP_GET, [this]() { sendStatus(); });
    server.on("/api/sd", HTTP_GET, [this]() { sendStatus(); });
    server.on("/api/survey/start", HTTP_POST, [this]() { startRequest(); });
    server.on("/api/survey/delete", HTTP_POST, [this]() { deleteRequest(); });
    server.on("/api/survey/stop", HTTP_POST, [this]() {
      if (!authorized()) return;
      String session; { Lock lock(_mutex); session = _session; }
      if (_server->arg("session") != session || !session.length()) { reply(409, "This is not the current recording."); return; }
      if (recordingBusy()) { _stopRequested = true; setMessage("Finishing recording and saving queued observations."); }
      reply(200, "Finish requested; the SD card retains the recording.");
    });
    server.on("/api/sd", HTTP_POST, [this]() { maintenanceRequest(); });
    _phase = Maintenance;
    strlcpy(_command.action, "probe", sizeof(_command.action));
    if (xTaskCreate([](void *arg) { static_cast<SdSurvey *>(arg)->worker(); }, "sd-survey", 8192, this, 1, nullptr) != pdPASS) {
      _phase = Idle; _workerAvailable = false; _sdMessage = "Could not start the SD worker; restart the base.";
    } else _workerAvailable = true;
  }

  // Called only by the main task: receiver configuration shares the GNSS UART.
  void service() {
    if (_phase == AwaitConfigure) {
      char utc[16];
      if (!_getUtc || !_getUtc(utc, sizeof(utc)) || !SdSurveyProtocol::utcName(utc)) {
        setMessage("GNSS date/time became unavailable during SD preparation; no observations were recorded."); _phase = Stopping; return;
      }
      { Lock lock(_mutex); _actualStartedUtc = utc; }
      _needsRestore = !_stopRequested;
      const bool configured = !_stopRequested && _configure(true);
      if (!configured) { setMessage(_stopRequested ? "Recording canceled before start." : "Receiver did not acknowledge raw recording configuration."); _phase = Stopping; }
      else {
        _startedMs = _lastRawMs = millis(); _lastRecoveryMs = millis();
        _active = true; _phase = Recording; setMessage("Recording to SD card. You may disconnect from Wi-Fi.");
      }
    }
    if (_phase == Recording) {
      if (!_silenceNoted && uint32_t(millis() - _lastRawMs.load()) >= 15000) {
        _silenceNoted = true; setMessage("No RAWX measurements for 15 seconds. Recording remains active and receiver recovery will retry.");
      }
      if (_stopRequested || uint32_t(millis() - _startedMs.load()) >= _durationSeconds.load() * 1000u) {
        if (!_stopRequested) setMessage("Capture time limit reached; finishing the SD file.");
        _elapsedSeconds = (millis() - _startedMs.load()) / 1000;
        _active = false; _phase = Stopping;
      } else if ((_recoverWanted || uint32_t(millis() - _lastRawMs.load()) >= 15000) &&
                 uint32_t(millis() - _lastRecoveryMs) >= 60000) {
        _lastRecoveryMs = millis(); _recoverWanted = false;
        // Suppress configuration-transition bytes without changing the session.
        _acceptFrames = false; ++_recoveries;
        const bool ok = _recover && _recover();
        _acceptFrames = true;
        setMessage(ok ? "Receiver recovery acknowledged; recording continues." : "Waiting for receiver measurements; recovery will retry and recording remains active.");
      }
    }
    if (_phase == AwaitRestore) {
      _restoreAcknowledged = !_needsRestore || _configure(false);
      _needsRestore = false; _phase = Finalizing;
    }
  }

  void message(uint8_t cls, uint8_t id, const uint8_t *payload, uint16_t length) {
    if (!active() || !_acceptFrames || !((cls == 2 && (id == 0x15 || id == 0x13)) || (cls == 1 && id == 7))) return;
    const bool raw = cls == 2 && id == 0x15;
    if (raw) {
      double tow = 0; uint16_t week = 0;
      if (length >= 16) { memcpy(&tow, payload, 8); memcpy(&week, payload + 8, 2); }
      if (length < 16 || payload[13] != 1 || length != 16u + uint16_t(payload[11]) * 32u ||
          !std::isfinite(tow) || tow < 0 || tow >= 604800 || week < 2086 || week > 6300) {
        ++_invalidMeasurements; return;
      }
      _lastRawMs = millis(); ++_receivedEpochs;
      _silenceNoted = false;
    }
    if (uint32_t(length) + 8 > sizeof(_frame) || !_queue.push(cls, id, payload, length, raw ? 0 : 8192)) {
      ++_droppedFrames; if (raw) ++_droppedEpochs; return;
    }
    _bufferPeak = max(_bufferPeak.load(), _queue.used());
  }

 private:
  enum Phase : uint8_t { Idle, Reserved, Preparing, AwaitConfigure, Recording, Stopping, AwaitRestore, Finalizing, Maintenance, Downloading, Deleting };
  struct Lock {
    SemaphoreHandle_t mutex; explicit Lock(SemaphoreHandle_t m) : mutex(m) { if (mutex) xSemaphoreTake(mutex, portMAX_DELAY); }
    ~Lock() { if (mutex) xSemaphoreGive(mutex); }
  };
  struct Command {
    char action[8] = {}, utc[16] = {}, session[33] = {}, cid[33] = {};
    char filename[34] = {};
    char marker[41] = {}, antenna[41] = {}, height[24] = {}, receiver[41] = {}, observer[41] = {};
    char antennaSerial[41] = {}, receiverSerial[41] = {};
    uint32_t duration = 0;
  } _command;
  struct Entry { String name, utc, state, report; uint32_t bytes = 0, duration = 0; };
  WebServer *_server = nullptr;
  bool (*_configure)(bool) = nullptr, (*_getUtc)(char *, size_t) = nullptr, (*_recover)() = nullptr;
  SPIClass _spi{HSPI}; SdFat32 _sd; File32 _file, _downloadFile;
  WiFiServer _downloads{81}; WiFiClient _client;
  SemaphoreHandle_t _mutex = nullptr;
  std::atomic<Phase> _phase{Idle};
  std::atomic<bool> _active{false}, _recordingBusy{false}, _storageReady{false}, _stopRequested{false}, _recoverWanted{false};
  bool _workerAvailable = false, _needsRestore = false, _acceptFrames = true, _silenceNoted = false;
  std::atomic<bool> _restoreAcknowledged{true};
  std::atomic<uint32_t> _bytes{0}, _epochs{0}, _receivedEpochs{0}, _durationSeconds{0}, _elapsedSeconds{0}, _startedMs{0}, _lastRawMs{0};
  std::atomic<uint32_t> _rejectedFrames{0}, _uartErrors{0}, _droppedFrames{0}, _droppedEpochs{0}, _bufferPeak{0};
  std::atomic<uint32_t> _recoveries{0}, _observationGaps{0}, _maxGapMs{0}, _invalidMeasurements{0}, _writeRetries{0}, _syncFailures{0};
  std::atomic<uint32_t> _diagnosticFailures{0};
  std::atomic<uint32_t> _firstRawGpsSecond{0}, _lastRawGpsSecond{0}, _measurementEpochs{0};
  uint32_t _lastRecoveryMs = 0, _lastSync = 0, _lastReport = 0, _startReset = 0;
  std::unique_ptr<uint8_t[]> _ring;
  SdSurveyProtocol::FrameQueue _queue;
  SdSurveyProtocol::ObservationGapTracker _observationTiming;
  uint8_t _frame[8192];
  String _token, _session, _filename, _reportName, _startedUtc, _actualStartedUtc, _message = "Detecting SD card.", _files = "[]";
  String _sdMessage = "Detecting SD card.", _cid, _lastState = "idle";
  bool _detected = false, _mounted = false, _formatted = false, _verified = false, _repairPending = false, _storageFault = false;
  uint32_t _capacityMiB = 0, _freeMiB = 0, _sectors = 0, _fatType = 0, _errorCode = 0, _errorData = 0;
  String _requestText, _header; size_t _headerAt = 0, _blockAt = 0, _blockLength = 0;
  uint8_t _downloadBlock[2048]; uint32_t _remaining = 0, _downloadActivity = 0;

  void setMessage(const char *message) { Lock lock(_mutex); _message = message; }
  void reply(int code, const String &message) { _server->sendHeader("Cache-Control", "no-store"); _server->send(code, "text/plain", message); }
  bool authorized() {
    if (_server->arg("token") == _token) return true;
    reply(403, "Reload this page before continuing."); return false;
  }
  bool reserve() { Phase expected = Idle; return _phase.compare_exchange_strong(expected, Reserved); }
  static String jsonValue(const String &json, const char *key) {
    int at = json.indexOf(String('"') + key + "\":"); if (at < 0) return "";
    at += strlen(key) + 3;
    if (json[at] == '"') { const int end = json.indexOf('"', at + 1); return end >= 0 ? json.substring(at + 1, end) : String(); }
    int end = at; while (end < int(json.length()) && json[end] != ',' && json[end] != '}') ++end;
    return json.substring(at, end);
  }
  static const char *phaseName(Phase p) {
    switch (p) { case Preparing: case AwaitConfigure: return "preparing"; case Recording: return "recording";
      case Stopping: case AwaitRestore: case Finalizing: return "finishing"; case Maintenance: return "maintenance";
      case Downloading: return "downloading"; case Deleting: return "deleting"; case Reserved: return "preparing"; default: return "idle"; }
  }

  void startRequest() {
    if (!authorized()) return;
    const String session = _server->arg("session");
    bool valid = session.length() == 32;
    for (size_t i = 0; i < session.length(); ++i) valid = valid && isxdigit(static_cast<unsigned char>(session[i]));
    if (!valid) { reply(400, "Invalid recording session."); return; }
    bool existing; { Lock lock(_mutex); existing = session == _session; }
    if (existing) { reply(recordingBusy() ? 200 : 409, recordingBusy() ? "Recording already requested." : "This recording has finished. Start with a new session."); return; }
    uint32_t seconds;
    if (!SdSurveyProtocol::duration(_server->arg("hours").c_str(), seconds)) { reply(400, "Capture limit must be 0.1 to 48.0 hours, in 0.1-hour steps."); return; }
    char utc[16];
    if (!_getUtc || !_getUtc(utc, sizeof(utc)) || !SdSurveyProtocol::utcName(utc)) { reply(409, "Waiting for a fresh, fully resolved GNSS date and time. No recording started."); return; }
    if (!_workerAvailable) { reply(503, "SD worker is unavailable; restart the base."); return; }
    if (!reserve()) { reply(409, "Finish the current recording, download or SD operation first."); return; }
    _command = Command{};
    strlcpy(_command.session, session.c_str(), sizeof(_command.session)); strlcpy(_command.utc, utc, sizeof(_command.utc));
    strlcpy(_command.marker, _server->arg("marker").c_str(), sizeof(_command.marker));
    strlcpy(_command.antenna, _server->arg("antenna").c_str(), sizeof(_command.antenna));
    strlcpy(_command.height, _server->arg("height").c_str(), sizeof(_command.height));
    strlcpy(_command.receiver, _server->arg("receiver").c_str(), sizeof(_command.receiver));
    strlcpy(_command.observer, _server->arg("observer").c_str(), sizeof(_command.observer));
    strlcpy(_command.antennaSerial, _server->arg("antennaSerial").c_str(), sizeof(_command.antennaSerial));
    strlcpy(_command.receiverSerial, _server->arg("receiverSerial").c_str(), sizeof(_command.receiverSerial));
    _command.duration = seconds;
    { Lock lock(_mutex); _session = session; _startedUtc = utc; _filename = ""; _reportName = ""; _lastState = "preparing"; }
    _stopRequested = false; _recordingBusy = true; _durationSeconds = seconds; _phase = Preparing;
    reply(202, "Preparing the SD card and receiver. Check status for confirmation.");
  }

  void deleteRequest() {
    if (!authorized()) return;
    const String name = _server->arg("filename"), cid = _server->arg("cid");
    if (!SdSurveyProtocol::managedName(name.c_str()) || _server->arg("confirm") != name) {
      reply(400, "Choose a recording and confirm its filename before deleting."); return;
    }
    if (!_workerAvailable) { reply(503, "SD worker is unavailable; restart the base."); return; }
    if (!reserve()) { reply(409, "Finish the recording, download or SD operation before deleting."); return; }
    bool sameCard; { Lock lock(_mutex); sameCard = _mounted && cid.length() && cid == _cid; }
    if (!sameCard) { _phase = Idle; reply(409, "Reload the survey page and check the SD card before deleting."); return; }
    _command = Command{};
    strlcpy(_command.filename, name.c_str(), sizeof(_command.filename));
    strlcpy(_command.cid, cid.c_str(), sizeof(_command.cid));
    setMessage("Deleting the selected recording and diagnostics.");
    _phase = Deleting; reply(202, "Deletion requested. Check the recording list for completion.");
  }

  void maintenanceRequest() {
    if (!authorized()) return;
    const String action = _server->arg("action");
    if (action != "probe" && action != "format" && action != "test") { reply(400, "Unknown SD operation."); return; }
    if (action == "format" && _server->arg("confirm") != "ERASE") { reply(400, "Formatting requires explicit erase confirmation."); return; }
    if (!_workerAvailable) { reply(503, "SD worker is unavailable; restart the base."); return; }
    if (!reserve()) { reply(409, "Finish the recording or download before SD maintenance."); return; }
    _command = Command{}; strlcpy(_command.action, action.c_str(), sizeof(_command.action));
    strlcpy(_command.cid, _server->arg("cid").c_str(), sizeof(_command.cid));
    _phase = Maintenance; reply(202, "SD operation started.");
  }

  void sendStatus() {
    char utc[16]; const bool timeReady = _getUtc && _getUtc(utc, sizeof(utc));
    const Phase phase = _phase.load();
    JsonWriter json(6500), sd(1000);
    String files, filename, session, message;
    {
      Lock lock(_mutex);
      json.add("state", phase == Idle ? _lastState : phaseName(phase)); json.add("message", _message);
      json.add("session", _session); json.add("filename", _filename); json.add("reportName", _reportName); json.add("startedUtc", _startedUtc);
      json.add("actualStartedUtc", _actualStartedUtc);
      for (JsonWriter *j : {&json, &sd}) {
        j->add("detected", _detected); j->add("mounted", _mounted); j->add("ready", storageReady());
        // During capture estimate growth without scanning FAT and delaying writes.
        const uint32_t growth = active() ? _bytes.load() / 1048576u : 0;
        const uint32_t free = _freeMiB > growth ? _freeMiB - growth : 0;
        j->add("capacityMiB", _capacityMiB); j->add("freeMiB", free);
        j->add("usedMiB", _capacityMiB > free ? _capacityMiB - free : 0); j->add("spaceEstimated", active());
        j->add("fatType", _fatType); j->add("cid", _cid);
        j->add("formatted", _formatted); j->add("readWriteVerified", _verified); j->add("repairPending", _repairPending);
        j->add("errorCode", _errorCode); j->add("errorData", _errorData);
      }
      sd.add("message", _sdMessage); json.add("sdMessage", _sdMessage);
      files = _files; filename = _filename; session = _session;
    }
    json.add("active", active()); json.add("busy", busy()); json.add("recordingBusy", recordingBusy());
    json.add("timeReady", timeReady); json.add("token", _token);
    json.add("elapsedSeconds", uint32_t(active() ? (millis() - _startedMs.load()) / 1000 : _elapsedSeconds.load()));
    json.add("durationSeconds", _durationSeconds.load()); json.add("bytes", _bytes.load()); json.add("epochs", _epochs.load());
    json.add("receivedEpochs", _receivedEpochs.load()); json.add("rejectedFrames", _rejectedFrames.load()); json.add("uartErrors", _uartErrors.load());
    json.add("measurementEpochs", _measurementEpochs.load()); json.add("observationSeconds", _lastRawGpsSecond >= _firstRawGpsSecond ? _lastRawGpsSecond.load() - _firstRawGpsSecond.load() : 0);
    json.add("droppedFrames", _droppedFrames.load()); json.add("droppedEpochs", _droppedEpochs.load());
    json.add("invalidMeasurements", _invalidMeasurements.load()); json.add("recoveries", _recoveries.load());
    json.add("observationGaps", _observationGaps.load()); json.add("maxGapMs", _maxGapMs.load());
    json.add("bufferedBytes", _queue.used()); json.add("bufferCapacity", _queue.capacity()); json.add("bufferPeak", _bufferPeak.load());
    json.add("writeRetries", _writeRetries.load()); json.add("syncFailures", _syncFailures.load());
    json.add("diagnosticFailures", _diagnosticFailures.load()); json.add("lastRawAgeSeconds", uint32_t(active() ? (millis() - _lastRawMs.load()) / 1000 : 0));
    json.add("restoreAcknowledged", _restoreAcknowledged.load()); json.add("build", __DATE__ " " __TIME__);
    json.add("pins", "HSPI: CS IO25; DI/MOSI TCK/IO13; DO/MISO IO32; CLK TMS/IO14; GND; breakout 5V to 5V. LoRa uses VSPI 18/19/23.");
    String result = json.finish(); result.remove(result.length() - 1); result += ",\"sd\":" + sd.finish() + ",\"files\":" + files + "}";
    _server->sendHeader("Cache-Control", "no-store"); _server->sendHeader("X-Survey-Busy", busy() ? "1" : "0");
    _server->sendHeader("X-Survey-Active", active() ? "1" : "0"); _server->sendHeader("X-Survey-Session", session);
    _server->sendHeader("X-Survey-Filename", filename); _server->send(200, "application/json", result);
  }

  void beginSpi() { _spi.begin(14, 32, 13, 25); gpio_pullup_en(GPIO_NUM_32); }
  bool mountedCardMatches(const char *expectedCid) {
    if (!_mounted || _repairPending || _sd.sdErrorCode() || !_sd.card() || _cid != expectedCid) return false;
    cid_t cid{};
    if (!_sd.card()->readCID(&cid)) return false;
    char text[33];
    for (size_t i = 0; i < sizeof(cid); ++i) snprintf(text + 2 * i, 3, "%02x", reinterpret_cast<const uint8_t *>(&cid)[i]);
    return strcmp(text, expectedCid) == 0;
  }
  bool mountCard(bool allowRepair, bool forceFormat = false, const char *expectedCid = "") {
    _storageReady = false; _sd.end(); beginSpi();
    bool detected = _sd.cardBegin(SdSpiConfig(25, SHARED_SPI | USER_SPI_BEGIN, SD_SCK_MHZ(4), &_spi));
    cid_t cid{}; uint32_t sectors = 0; String cidText;
    detected = detected && _sd.card()->readCID(&cid) && (sectors = _sd.card()->sectorCount()) != 0;
    if (detected) for (const uint8_t b : reinterpret_cast<const uint8_t (&)[16]>(cid)) { char hex[3]; snprintf(hex, sizeof(hex), "%02x", b); cidText += hex; }
    bool mounted = detected && _sd.volumeBegin();
    int32_t freeClusters = mounted ? _sd.freeClusterCount() : -1;
    bool formatted = false;
    String message;
    const bool changed = *expectedCid && cidText != expectedCid;
    if (!detected) message = "No SD card response. Check insertion, power and wiring. Base corrections remain available.";
    else if (changed) message = "Card identity changed. Detect the card again before formatting.";
    else if (forceFormat || (allowRepair && (!mounted || freeClusters <= 0))) {
      if (sectors < 0x400000 || sectors > 0x4000000) { mounted = false; message = "Automatic FAT32 formatting supports 2–32 GiB cards; use a compatible card."; }
      else {
        setMessage("Formatting the detected SD card as FAT32; existing files are being erased.");
        formatted = _sd.format(); mounted = formatted && _sd.volumeBegin();
        freeClusters = mounted ? _sd.freeClusterCount() : -1;
        message = mounted && freeClusters > 0 ? "SD card formatted as FAT32 and ready." : "SD formatting or remount failed; check card and power.";
      }
    } else message = mounted && freeClusters > 0 ? "SD card ready." : "SD filesystem unavailable; capture preflight can format the detected card.";
    const bool ready = detected && mounted && freeClusters > 0 && !changed;
    {
      Lock lock(_mutex); if (_cid != cidText || formatted || !detected) _verified = false;
      _detected = detected; _mounted = mounted; _cid = cidText; _sectors = sectors;
      _capacityMiB = sectors / 2048; _freeMiB = freeClusters > 0 ? uint64_t(freeClusters) * _sd.sectorsPerCluster() / 2048 : 0;
      _fatType = mounted ? _sd.fatType() : 0; _formatted = formatted; _sdMessage = message;
      _errorCode = _sd.sdErrorCode(); _errorData = _sd.sdErrorData();
      if (ready) _repairPending = false;
    }
    _storageReady = ready; return ready;
  }

  bool verifyCard() {
    // A fixed private scratch name is never overwritten: stale or user-created
    // scratch files simply cause a new random name to be selected.
    char name[32]; snprintf(name, sizeof(name), "SDCHECK_%08lx.tmp", (unsigned long)esp_random());
    File32 f = _sd.open(name, O_RDWR | O_CREAT | O_EXCL);
    if (!f) return false;
    uint8_t block[512]; for (size_t i = 0; i < sizeof(block); ++i) block[i] = uint8_t(i * 131 + 17);
    bool ok = true;
    for (unsigned i = 0; i < 128 && ok; ++i) { ok = f.write(block, sizeof(block)) == sizeof(block); delay(1); }
    ok = ok && f.sync(); f.close();
    f = _sd.open(name, O_RDONLY); ok = ok && f && f.fileSize() == 65536;
    for (unsigned b = 0; b < 128 && ok; ++b) {
      ok = f.read(block, sizeof(block)) == sizeof(block);
      for (size_t i = 0; i < sizeof(block) && ok; ++i) ok = block[i] == uint8_t(i * 131 + 17);
      delay(1);
    }
    f.close(); _sd.remove(name); return ok;
  }

  String readText(const String &name) {
    File32 f = _sd.open(name.c_str(), O_RDONLY); String result;
    if (f && f.fileSize() <= 8192) {
      if (!result.reserve(f.fileSize())) { f.close(); return ""; }
      if (!SdSurveyProtocol::readDiagnostic(f, f.fileSize(), [&](const uint8_t *bytes, size_t n) { result.concat(reinterpret_cast<const char *>(bytes), n); })) result = "";
    }
    f.close(); return result;
  }
  String readReport(const String &name) {
    for (const String candidate : {name, String(name + ".bak"), String(name + ".tmp")}) {
      const String result = readText(candidate);
      if (result.startsWith("{") && result.endsWith("}") && result.indexOf("esp32-opus-sd-v1") >= 0) return result;
    }
    return "";
  }
  bool writeText(const String &name, const String &text) {
    // Keep the previous complete diagnostic checkpoint until the replacement
    // has reached the card. On reboot readReport also checks .bak and .tmp.
    const String temporary = name + ".tmp", backup = name + ".bak";
    File32 f = _sd.open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
    if (!f) return false;
    const bool written = f.write(text.c_str(), text.length()) == text.length();
    const bool synced = written && f.sync(); f.close();
    if (!synced) return false;
    return SdSurveyProtocol::replaceCheckpoint(_sd, name.c_str(), temporary.c_str(), backup.c_str());
  }
  Entry fileEntry(const char *name, uint32_t bytes) {
    Entry entry; entry.name = name; entry.bytes = bytes; entry.utc = entry.name.substring(5, 20);
    entry.report = entry.name.substring(0, 29) + ".json";
    const String report = readReport(entry.report);
    entry.state = jsonValue(report, "state"); entry.duration = strtoul(jsonValue(report, "elapsedSeconds").c_str(), nullptr, 10);
    if (entry.state != "complete" && entry.state != "error" && !(active() && entry.name == _filename)) entry.state = "interrupted";
    if (!entry.state.length()) entry.state = "interrupted";
    return entry;
  }
  void scanFiles(bool recoverInterrupted = false) {
    Entry newest[10]; size_t count = 0;
    File32 root = _sd.open("/", O_RDONLY), f;
    while (f.openNext(&root, O_RDONLY)) {
      char name[48]; f.getName(name, sizeof(name)); const bool valid = !f.isDir() && SdSurveyProtocol::managedName(name);
      const uint32_t bytes = f.fileSize(); f.close(); if (!valid) continue;
      Entry e = fileEntry(name, bytes);
      if (recoverInterrupted && e.state == "interrupted") {
        String old = readReport(e.report);
        if (old.endsWith("}") && old.indexOf("\"state\":") >= 0) {
          const int start = old.indexOf("\"state\":") + 8, end = old.indexOf('"', start + 1);
          if (old[start] == '"' && end > start) { old = old.substring(0, start) + "\"interrupted\"" + old.substring(end + 1); }
          old.remove(old.length() - 1); old += ",\"recoveredBytes\":" + String(bytes) + ",\"recoveryResetReason\":" + String(uint32_t(esp_reset_reason())) + "}";
        } else {
          JsonWriter j(700); j.add("format", "esp32-opus-sd-v1"); j.add("state", "interrupted"); j.add("filename", e.name);
          j.add("startedUtc", e.utc); j.add("bytes", bytes); j.add("elapsedSeconds", e.duration);
          j.add("message", "Recovered a saved file prefix after restart. The last unsynced seconds may be missing.");
          j.add("recoveryResetReason", uint32_t(esp_reset_reason())); old = j.finish();
        }
        writeText(e.report, old);
      }
      size_t at = 0; while (at < count && newest[at].name > e.name) ++at;
      if (at >= 10) continue;
      if (count < 10) ++count;
      for (size_t i = count - 1; i > at; --i) newest[i] = newest[i - 1];
      newest[at] = e;
    }
    root.close(); String files = "[";
    for (size_t i = 0; i < count; ++i) {
      JsonWriter j(450); j.add("name", newest[i].name); j.add("reportName", newest[i].report); j.add("startedUtc", newest[i].utc);
      j.add("durationSeconds", newest[i].duration); j.add("bytes", newest[i].bytes); j.add("state", newest[i].state);
      if (i) files += ',';
      files += j.finish();
    }
    const int32_t freeClusters = _sd.freeClusterCount();
    files += ']'; { Lock lock(_mutex); _files = files;
      if (freeClusters >= 0) {
        _freeMiB = uint64_t(freeClusters) * _sd.sectorsPerCluster() / 2048;
        if (!_repairPending && _mounted && freeClusters > 0 && !_storageReady) {
          _storageReady = true; _sdMessage = "SD card ready.";
        }
      }
    }
  }
  bool pruneForStart() {
    // Names are a reserved, exact managed pattern; unrelated card files survive.
    while (true) {
      File32 root = _sd.open("/", O_RDONLY), f; String oldest; unsigned count = 0;
      if (!root) return false;
      while (f.openNext(&root, O_RDONLY)) {
        char name[48]; f.getName(name, sizeof(name)); const bool valid = !f.isDir() && SdSurveyProtocol::managedName(name); f.close();
        if (valid) { ++count; if (!oldest.length() || String(name) < oldest) oldest = name; }
      }
      root.close(); if (count < 10) return true;
      const String report = oldest.substring(0, 29) + ".json";
      const String temporary = report + ".tmp", backup = report + ".bak";
      if (!SdSurveyProtocol::removeRecording(_sd, oldest.c_str(), report.c_str(), temporary.c_str(), backup.c_str())) return false;
      delay(1);
    }
  }

  String diagnostic(const char *state) {
    JsonWriter j(2600);
    j.add("format", "esp32-opus-sd-v1"); j.add("state", state);
    { Lock lock(_mutex); j.add("filename", _filename); j.add("startedUtc", _startedUtc); j.add("actualStartedUtc", _actualStartedUtc); j.add("session", _session); j.add("message", _message); j.add("cardCid", _cid); }
    j.add("elapsedSeconds", uint32_t(active() ? (millis() - _startedMs.load()) / 1000 : _elapsedSeconds.load()));
    j.add("durationSeconds", _durationSeconds.load()); j.add("bytes", _bytes.load()); j.add("epochs", _epochs.load());
    j.add("receivedEpochs", _receivedEpochs.load()); j.add("rejectedFrames", _rejectedFrames.load()); j.add("uartErrors", _uartErrors.load());
    j.add("measurementEpochs", _measurementEpochs.load()); j.add("firstRawGpsSecond", _firstRawGpsSecond.load()); j.add("lastRawGpsSecond", _lastRawGpsSecond.load());
    j.add("observationSeconds", _lastRawGpsSecond >= _firstRawGpsSecond ? _lastRawGpsSecond.load() - _firstRawGpsSecond.load() : 0);
    j.add("droppedFrames", _droppedFrames.load()); j.add("droppedEpochs", _droppedEpochs.load()); j.add("invalidMeasurements", _invalidMeasurements.load());
    j.add("recoveries", _recoveries.load()); j.add("observationGaps", _observationGaps.load()); j.add("maxGapMs", _maxGapMs.load());
    j.add("bufferPeak", _bufferPeak.load()); j.add("bufferCapacity", _queue.capacity()); j.add("writeRetries", _writeRetries.load()); j.add("syncFailures", _syncFailures.load());
    j.add("diagnosticFailures", _diagnosticFailures.load()); j.add("lastRawAgeSeconds", uint32_t(_startedMs ? (millis() - _lastRawMs.load()) / 1000 : 0));
    j.add("restoreAcknowledged", _restoreAcknowledged.load()); j.add("sdErrorCode", uint32_t(_sd.sdErrorCode())); j.add("sdErrorData", uint32_t(_sd.sdErrorData()));
    JsonWriter metadata(650);
    metadata.add("marker", _command.marker); metadata.add("antenna", _command.antenna); metadata.add("height", _command.height);
    metadata.add("receiver", _command.receiver); metadata.add("observer", _command.observer);
    metadata.add("antennaSerial", _command.antennaSerial); metadata.add("receiverSerial", _command.receiverSerial);
    j.add("build", __DATE__ " " __TIME__); j.add("resetReason", _startReset); j.add("freeHeap", ESP.getFreeHeap());
    j.add("minFreeHeap", ESP.getMinFreeHeap()); j.add("syncIntervalSeconds", uint32_t(5));
    String result = j.finish(); result.remove(result.length() - 1); result += ",\"metadata\":" + metadata.finish() + "}"; return result;
  }
  void resetCounters() {
    _bytes = _epochs = _receivedEpochs = _elapsedSeconds = _startedMs = 0;
    _rejectedFrames = _uartErrors = _droppedFrames = _droppedEpochs = _bufferPeak = 0;
    _recoveries = _observationGaps = _maxGapMs = _invalidMeasurements = _writeRetries = _syncFailures = 0;
    _diagnosticFailures = 0; _silenceNoted = false; { Lock lock(_mutex); _actualStartedUtc = ""; }
    _firstRawGpsSecond = _lastRawGpsSecond = _measurementEpochs = 0;
    _observationTiming.reset();
    _storageFault = false; _recoverWanted = false; _restoreAcknowledged = true; _acceptFrames = true; _startReset = esp_reset_reason();
    _queue.reset();
  }
  void prepareCapture() {
    resetCounters(); setMessage("Checking SD storage before recording.");
    bool ready = mountCard(false);
    // Retention usually creates ample room without reformatting a nearly-full card.
    if (_mounted && !pruneForStart()) { preparationFailed("Could not remove the oldest managed recording; check or format the SD card."); return; }
    if (!ready) ready = mountCard(true);
    if (!ready) { preparationFailed("SD card is unavailable; base operation continues."); return; }
    if (!verifyCard()) {
      // One bounded, idle repair attempt is explicitly authorized by the user.
      if (!mountCard(false, true) || !verifyCard()) { preparationFailed("SD write/read verification failed after one format attempt."); return; }
    }
    { Lock lock(_mutex); _verified = true; }
    if (!_ring) {
      uint32_t size = ESP.getFreeHeap() >= 145000 && ESP.getMaxAllocHeap() >= 65536 ? 65536 : 32768;
      _ring.reset(new (std::nothrow) uint8_t[size]);
      if (!_ring && size > 32768) { size = 32768; _ring.reset(new (std::nothrow) uint8_t[size]); }
      if (!_ring) { preparationFailed("Not enough RAM for the SD observation buffer."); return; }
      _queue.begin(_ring.get(), size);
    }
    char filename[48]; snprintf(filename, sizeof(filename), "BASE_%s_%.8s.ubx", _command.utc, _command.session);
    _file = _sd.open(filename, O_WRONLY | O_CREAT | O_EXCL);
    if (!_file) { preparationFailed("Could not create a new SD recording without overwriting an existing file."); return; }
    { Lock lock(_mutex); _filename = filename; _reportName = _filename.substring(0, 29) + ".json"; }
    if (!writeText(_reportName, diagnostic("preparing")) || !_file.sync()) { _file.close(); preparationFailed("Could not persist new recording metadata."); return; }
    _lastSync = _lastReport = millis(); _phase = AwaitConfigure;
  }
  void preparationFailed(const char *reason) {
    setMessage(reason); { Lock lock(_mutex); _lastState = "error"; }
    if (_mounted) scanFiles();
    _recordingBusy = false; _phase = Idle;
  }
  void storageFailure(const char *message) {
    _storageFault = true; _storageReady = false;
    { Lock lock(_mutex); _repairPending = true; _sdMessage = "SD write failed. Saved data is retained; repair is deferred until a new capture or explicit format."; }
    // Only the producer/main task publishes Stopping. It first finishes any
    // in-flight message callback, so the worker cannot close ahead of a late push.
    setMessage(message); _stopRequested = true;
  }
  bool writeFrame(size_t length) {
    if (_bytes > 0xff000000u - length) { storageFailure("FAT32 file size limit reached; available observations are being saved."); return false; }
    const uint32_t before = _bytes.load();
    uint32_t retries = 0;
    const bool written = SdSurveyProtocol::appendFrame(_file, _frame, length, before, retries, []() { delay(20); });
    _writeRetries += retries;
    if (written) {
      _bytes += length;
      if (_frame[2] == 2 && _frame[3] == 0x15) {
        ++_epochs; double tow; uint16_t week; memcpy(&tow, _frame + 6, 8); memcpy(&week, _frame + 14, 2);
        // Compare only successfully saved observations, including gaps caused
        // by rejected UART frames or dropped queue entries. Keep millis() for
        // the separate live receiver-silence/recovery watchdog.
        const uint32_t gap = _observationTiming.observe(week, tow);
        if (gap) { ++_observationGaps; _maxGapMs = max(_maxGapMs.load(), gap); }
        const uint32_t gpsSecond = uint32_t(week) * 604800u + uint32_t(tow);
        if (!_firstRawGpsSecond) _firstRawGpsSecond = gpsSecond;
        _lastRawGpsSecond = gpsSecond;
        if (_frame[17]) ++_measurementEpochs;
      }
      return true;
    }
    storageFailure("SD card could not save observations after retries. The available prefix is retained; no automatic erase was attempted."); return false;
  }
  void recordWork() {
    size_t length; unsigned drained = 0;
    while (drained++ < 16 && (length = _queue.pop(_frame, sizeof(_frame))) != 0) {
      if (_storageFault) { ++_droppedFrames; if (_frame[2] == 2 && _frame[3] == 0x15) ++_droppedEpochs; }
      else if (!writeFrame(length)) { ++_droppedFrames; if (_frame[2] == 2 && _frame[3] == 0x15) ++_droppedEpochs; }
    }
    if (!_storageFault && _phase == Recording && uint32_t(millis() - _lastSync) >= 5000) {
      _lastSync = millis();
      uint32_t failures = 0; const bool synced = SdSurveyProtocol::syncFile(_file, failures, []() { delay(20); }); _syncFailures += failures;
      if (!synced) storageFailure("SD sync failed after retries. Available observations are retained; repair will wait until recording has ended.");
    }
    if (!_storageFault && _phase == Recording && uint32_t(millis() - _lastReport) >= 30000) {
      _lastReport = millis();
      if (!writeText(_reportName, diagnostic("recording"))) { ++_diagnosticFailures; setMessage("Diagnostic file update failed; observation recording continues and diagnostics will retry."); }
    }
    if (_phase == Stopping && !_queue.used()) {
      if (_file && !_file.sync()) { ++_syncFailures; _storageFault = true; }
      _file.close(); writeText(_reportName, diagnostic(_storageFault ? "error" : "finishing")); _phase = AwaitRestore;
    }
  }
  void finishCapture() {
    const char *state = _storageFault || !_epochs ? "error" : "complete";
    if (!_storageFault && _epochs) setMessage(_restoreAcknowledged ? "Recording saved to SD. Base receiver configuration restored." : "Recording saved to SD; base receiver recovery is still required.");
    else if (!_storageFault) setMessage("Recording ended without RAWX observations. Check GNSS status; the diagnostic report is saved.");
    if (!writeText(_reportName, diagnostic(state))) { _storageFault = true; state = "error"; setMessage("Recording data was closed, but final diagnostics could not be written. Check the SD card."); }
    { Lock lock(_mutex); _lastState = state; }
    scanFiles(); _recordingBusy = false; _phase = Idle;
  }

  void deleteRecording() {
    // Recheck identity without discarding SdFat's maintained free-cluster count.
    // After an error or card change, remount to rebuild it; deletion never formats.
    if (!mountedCardMatches(_command.cid)) mountCard(false, false, _command.cid);
    if (!_mounted || _cid != _command.cid) {
      setMessage("Recording was not deleted: the original SD card is unavailable."); _phase = Idle; return;
    }
    const String name = _command.filename, report = name.substring(0, 29) + ".json";
    const String temporary = report + ".tmp", backup = report + ".bak";
    const bool ok = !_sd.exists(name.c_str()) ||
      SdSurveyProtocol::removeRecording(_sd, name.c_str(), report.c_str(), temporary.c_str(), backup.c_str());
    if (!ok) {
      Lock lock(_mutex); _repairPending = true; _storageReady = false;
      _sdMessage = "SD deletion failed. Check the card before continuing.";
    }
    if (ok && name == _filename) {
      resetCounters();
      Lock lock(_mutex); _filename = _reportName = _startedUtc = ""; _lastState = "idle";
    }
    scanFiles();
    setMessage(ok ? "Selected recording and diagnostics deleted." : "Could not finish deleting the recording. Check the SD card and recording list.");
    _phase = Idle;
  }

  void maintenance() {
    const bool format = strcmp(_command.action, "format") == 0;
    bool ok = mountCard(false, format, _command.cid);
    if (!format && _detected && !ok && !_repairPending) {
      if (_mounted && !pruneForStart()) { setMessage("SD retention cleanup failed; formatting was not attempted."); _phase = Idle; return; }
      ok = mountCard(true, false, _command.cid);
    }
    if (ok && (format || strcmp(_command.action, "test") == 0 || _formatted)) {
      ok = verifyCard(); { Lock lock(_mutex); _verified = ok; if (!ok) _sdMessage = "SD write/read verification failed."; }
      _storageReady = ok;
    }
    if (_mounted) scanFiles(true); else { Lock lock(_mutex); _files = "[]"; }
    { Lock lock(_mutex); _message = _sdMessage; _lastState = ok ? "idle" : "error"; }
    _phase = Idle;
  }

  void closeDownload() {
    _client.stop(); _downloadFile.close(); _requestText = _header = "";
    _blockAt = _blockLength = _headerAt = _remaining = 0;
    if (_phase == Downloading) _phase = Idle;
  }
  void downloadError(unsigned code, const char *reason) {
    _header = "HTTP/1.1 " + String(code) + " " + reason + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    _headerAt = 0; _remaining = 0;
  }
  void parseDownload() {
    const int end = _requestText.indexOf(" HTTP/1.");
    if (!_requestText.startsWith("GET /") || end < 5) { downloadError(400, "Bad Request"); return; }
    String name = _requestText.substring(5, end);
    if (name.startsWith("download?name=")) name = name.substring(14);
    if (!SdSurveyProtocol::managedName(name.c_str()) && !SdSurveyProtocol::managedName(name.c_str(), true)) { downloadError(404, "Not Found"); return; }
    _downloadFile = _sd.open(name.c_str(), O_RDONLY);
    if (!_downloadFile) { downloadError(404, "Not Found"); return; }
    const uint32_t size = _downloadFile.fileSize(); uint32_t first = 0, last = size ? size - 1 : 0;
    String lower = _requestText; lower.toLowerCase(); const int rangeAt = lower.indexOf("\r\nrange:"); bool partial = false;
    if (rangeAt >= 0) {
      const int valueAt = rangeAt + 8, lineEnd = _requestText.indexOf("\r\n", valueAt);
      String value = _requestText.substring(valueAt, lineEnd); value.trim();
      if (!SdSurveyProtocol::range(value.c_str(), size, first, last)) {
        downloadError(416, "Range Not Satisfiable"); _header = "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" + String(size) + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"; return;
      }
      partial = true;
    }
    if (!_downloadFile.seekSet(first)) { downloadError(500, "Read Failed"); return; }
    _remaining = size ? last - first + 1 : 0;
    _header = partial ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
    _header += "Content-Type: application/octet-stream\r\nContent-Disposition: attachment; filename=\"" + name + "\"\r\nAccept-Ranges: bytes\r\nCache-Control: no-store\r\n";
    if (partial) _header += "Content-Range: bytes " + String(first) + "-" + String(last) + "/" + String(size) + "\r\n";
    _header += "Content-Length: " + String(_remaining) + "\r\nConnection: close\r\n\r\n"; _headerAt = 0;
  }
  int sendNonblocking(const uint8_t *data, size_t length) {
    const int result = ::send(_client.fd(), data, length, MSG_DONTWAIT);
    if (result > 0) { _downloadActivity = millis(); return result; }
    if (result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
    return -1;
  }
  void downloadWork() {
    if (_phase != Idle && _phase != Downloading) {
      WiFiClient refused = _downloads.available();
      if (refused) { const char response[] = "HTTP/1.1 409 Busy\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"; ::send(refused.fd(), response, sizeof(response) - 1, MSG_DONTWAIT); refused.stop(); }
      return;
    }
    if (_phase == Idle) {
      WiFiClient next = _downloads.available(); if (!next) return;
      Phase expected = Idle;
      if (!_phase.compare_exchange_strong(expected, Downloading)) { next.stop(); return; }
      _client = next; _client.setNoDelay(true); _downloadActivity = millis(); _requestText = _header = "";
    }
    if (!_client.connected() || uint32_t(millis() - _downloadActivity) > 30000) { closeDownload(); return; }
    if (!_header.length()) {
      for (unsigned i = 0; i < 256 && _client.available(); ++i) { _requestText += char(_client.read()); if (_requestText.endsWith("\r\n\r\n")) break; }
      if (_requestText.length() > 2048 || uint32_t(millis() - _downloadActivity) > 5000) { closeDownload(); return; }
      if (!_requestText.endsWith("\r\n\r\n")) return;
      parseDownload();
    }
    if (_headerAt < _header.length()) {
      const int n = sendNonblocking(reinterpret_cast<const uint8_t *>(_header.c_str()) + _headerAt, _header.length() - _headerAt);
      if (n < 0) closeDownload(); else _headerAt += n; return;
    }
    if (_blockAt == _blockLength) {
      if (!_remaining) { closeDownload(); return; }
      const size_t wanted = min(size_t(_remaining), sizeof(_downloadBlock));
      const int n = _downloadFile.read(_downloadBlock, wanted);
      if (n != int(wanted)) { closeDownload(); return; }
      _blockLength = n; _blockAt = 0;
    }
    const int n = sendNonblocking(_downloadBlock + _blockAt, _blockLength - _blockAt);
    if (n < 0) closeDownload(); else { _blockAt += n; _remaining -= n; }
  }
  void worker() {
    _downloads.begin();
    for (;;) {
      switch (_phase.load()) {
        case Maintenance: maintenance(); break;
        case Deleting: deleteRecording(); break;
        case Preparing: prepareCapture(); break;
        case Recording: case Stopping: recordWork(); break;
        case Finalizing: finishCapture(); break;
        default: break;
      }
      downloadWork(); delay(1);
    }
  }
};
