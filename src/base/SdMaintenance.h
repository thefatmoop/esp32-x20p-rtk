#pragma once

#include "Dashboard.h"
#include "SurveyAssets.h"
#define DISABLE_FS_H_WARNING
#include <SdFat.h>
#include <atomic>
#include <driver/gpio.h>

// Base-only maintenance on HSPI. No formatting on boot or mount failure.
class SdMaintenance
{
public:
  bool busy() const { return _busy.load(std::memory_order_acquire); }

  void begin(WebServer &server, bool (*recording)())
  {
    _token = String(esp_random(), HEX) + String(esp_random(), HEX);
    server.on("/sd", HTTP_GET, [&server]() {
      server.sendHeader("Cache-Control", "no-store");
      server.send_P(200, "text/html", kSdHtml);
    });
    server.on("/api/sd", HTTP_GET, [this, &server]() {
      server.sendHeader("Cache-Control", "no-store");
      server.send(200, "application/json", busy() ? "{\"busy\":true}" : _result);
    });
    server.on("/api/sd", HTTP_POST, [this, &server, recording]() {
      server.sendHeader("Cache-Control", "no-store");
      const String action = server.arg("action");
      if (busy() || recording()) { server.send(409, "text/plain", "Finish the current recording or SD operation first."); return; }
      // A boot-scoped token prevents a cross-origin form from erasing the card.
      if (server.arg("token") != _token) { server.send(403, "text/plain", "Reload the SD page before continuing."); return; }
      if (action != "probe" && action != "test" && action != "format") { server.send(400, "text/plain", "Unknown SD action."); return; }
      if (action == "format" && (server.arg("confirm") != "ERASE" || server.arg("cid").length() != 32)) {
        server.send(400, "text/plain", "Formatting requires erase confirmation and the detected card ID."); return;
      }
      const bool started = start(action, server.arg("cid"));
      server.send(started ? 202 : 503, "text/plain", started ? "SD operation started." : "Could not start SD operation.");
    });
    start("probe", "");
  }

private:
  SPIClass _spi{HSPI};
  SdFat32 _sd;
  std::atomic<bool> _busy{false};
  String _token, _result = "{}", _action, _expectedCid;

  bool start(const String &action, const String &cid)
  {
    _action = action;
    _expectedCid = cid;
    _busy.store(true, std::memory_order_release);
    // SD operations run separately so formatting does not block GNSS service.
    if (xTaskCreate([](void *arg) {
          auto *self = static_cast<SdMaintenance *>(arg);
          self->run();
          self->_busy.store(false, std::memory_order_release);
          vTaskDelete(nullptr);
        }, "sd-maint", 6144, this, 1, nullptr) == pdPASS) return true;
    _busy.store(false, std::memory_order_release);
    return false;
  }

  void run()
  {
    const uint32_t started = millis();
    _sd.end();
    // SdFat.end() also ends SPI: always restore our nondefault pin mapping.
    beginSpi();
    // Conservative speed for the Adafruit level shifter and jumper wiring.
    bool detected = _sd.cardBegin(SdSpiConfig(25, SHARED_SPI | USER_SPI_BEGIN, SD_SCK_MHZ(4), &_spi));
    String cidText, message;
    uint32_t sectors = 0;
    if (detected) {
      cid_t cid{};
      detected = _sd.card()->readCID(&cid) && (sectors = _sd.card()->sectorCount()) != 0;
      if (detected) for (const uint8_t byte : reinterpret_cast<const uint8_t (&)[16]>(cid)) {
        char hex[3]; snprintf(hex, sizeof(hex), "%02x", byte); cidText += hex;
      }
    }
    bool mounted = detected && _sd.volumeBegin();
    bool formatted = false, verified = false, ok = false;
    String testFile;
    if (!detected) message = "Card communication failed. Check card insertion, power and wiring; no formatting attempted.";
    else if (_action == "format") {
      if (cidText != _expectedCid) message = "Card changed since detection. Detect it again before formatting.";
      else if (sectors < 0x400000 || sectors > 0x4000000) message = "This FAT32 formatter is enabled for 2-32 GiB cards only.";
      else {
        mounted = false;
        formatted = _sd.format();
        mounted = formatted && _sd.volumeBegin();
        if (!mounted || _sd.fatType() != 32) message = "FAT32 format or remount failed. Check power and retry detection.";
        else {
          verified = verify(testFile);
          ok = verified;
          message = verified ? "Formatted FAT32; 64 KiB write/read verification passed." : "Formatted FAT32, but write/read verification failed.";
        }
      }
    } else if (!mounted) message = "Card detected, but no compatible FAT filesystem could be mounted. Formatting is available.";
    else if (_action == "test") {
      verified = verify(testFile);
      ok = verified;
      message = verified ? "64 KiB write/read verification passed." : "Write/read verification failed. Check power, wiring and the card.";
    } else {
      ok = true;
      message = "Card detected and FAT filesystem mounted. No files changed.";
    }
    mounted = detected && (_sd.fatType() == 16 || _sd.fatType() == 32);
    JsonWriter json(1300);
    json.add("busy", false); json.add("ok", ok); json.add("operation", _action);
    json.add("detected", detected); json.add("mounted", mounted);
    json.add("fatType", uint32_t(mounted ? _sd.fatType() : 0));
    json.add("capacityMiB", sectors / 2048); json.add("sectors", sectors);
    json.add("cid", cidText); json.add("token", _token);
    json.add("formatted", formatted); json.add("readWriteVerified", verified);
    json.add("testBytes", uint32_t(verified ? 65536 : 0)); json.add("testFile", testFile);
    json.add("errorCode", uint32_t(_sd.sdErrorCode())); json.add("errorData", uint32_t(_sd.sdErrorData()));
    if (!detected) json.add("startupDiagnostic", startupDiagnostic());
    json.add("elapsedMs", uint32_t(millis() - started)); json.add("message", message);
    json.add("pins", "HSPI: CLK 14 (TMS), MISO 32, MOSI 13 (TCK), CS 25; startup 100 kHz, data 4 MHz");
    json.add("build", __DATE__ " " __TIME__);
    _result = json.finish();
    Serial.println(message);
  }

  void beginSpi()
  {
    _spi.begin(14, 32, 13, 25); // CLK=TMS, MISO=IO32, MOSI=TCK, CS=IO25.
    // Keep the card-to-ESP32 input defined while the card releases its output.
    gpio_pullup_en(GPIO_NUM_32);
  }

  String startupDiagnostic()
  {
    // Failed detection only: CMD0 resets protocol state, never writes storage.
    _sd.end();
    beginSpi();
    pinMode(25, OUTPUT);
    digitalWrite(25, HIGH);
    _spi.beginTransaction(SPISettings(100000, MSBFIRST, SPI_MODE0));
    uint8_t idle = 0;
    for (unsigned i = 0; i < 16; ++i) idle = _spi.transfer(0xff);
    digitalWrite(25, LOW);
    const uint8_t cmd[] = {0x40, 0, 0, 0, 0, 0x95};
    for (uint8_t b : cmd) _spi.transfer(b);
    char hex[4];
    String result = "CMD0 reply bytes at 100 kHz:";
    for (unsigned i = 0; i < 16; ++i) {
      snprintf(hex, sizeof(hex), " %02x", _spi.transfer(0xff));
      result += hex;
    }
    digitalWrite(25, HIGH);
    _spi.transfer(0xff);
    _spi.endTransaction();
    _spi.end();
    snprintf(hex, sizeof(hex), "%02x", idle);
    return result + "; deselected=" + hex;
  }

  bool verify(String &name)
  {
    const uint32_t seed = esp_random();
    char filename[32]; snprintf(filename, sizeof(filename), "SDTEST-%08lx.bin", static_cast<unsigned long>(seed));
    name = filename;
    File32 file = _sd.open(filename, O_WRONLY | O_CREAT | O_EXCL);
    if (!file) return false; // Never overwrite an existing file.
    uint8_t block[512];
    for (uint32_t offset = 0; offset < 65536; offset += sizeof(block)) {
      for (size_t i = 0; i < sizeof(block); ++i) block[i] = uint8_t(seed + (offset + i) * 131 + ((offset + i) >> 8));
      if (file.write(block, sizeof(block)) != sizeof(block)) { file.close(); return false; }
      delay(1);
    }
    const bool synced = file.sync();
    file.close();
    if (!synced) return false;
    // Remount before reading to verify persisted file metadata as well as data.
    _sd.end();
    beginSpi();
    if (!_sd.begin(SdSpiConfig(25, SHARED_SPI | USER_SPI_BEGIN, SD_SCK_MHZ(4), &_spi))) return false;
    file = _sd.open(filename, O_RDONLY);
    if (!file || file.fileSize() != 65536) { file.close(); return false; }
    for (uint32_t offset = 0; offset < 65536; offset += sizeof(block)) {
      if (file.read(block, sizeof(block)) != sizeof(block)) { file.close(); return false; }
      for (size_t i = 0; i < sizeof(block); ++i)
        if (block[i] != uint8_t(seed + (offset + i) * 131 + ((offset + i) >> 8))) { file.close(); return false; }
      delay(1);
    }
    file.close();
    return true;
  }
};
