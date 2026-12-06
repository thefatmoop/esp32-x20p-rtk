#pragma once

#include <Arduino.h>
#include <WebServer.h>
#include <WiFi.h>
#if defined(RTK_BASE_FIRMWARE)
#include "CaptureWebServer.h"
#endif

class JsonWriter
{
public:
  explicit JsonWriter(size_t reserveBytes = 3600);

  void add(const char *key, const String &value);
  void add(const char *key, const char *value);
  void add(const char *key, bool value);
  void add(const char *key, uint32_t value);
  void add(const char *key, int32_t value);
  void add(const char *key, float value, uint8_t decimals);
  String finish();

private:
  static String quoted(const String &value);
  void prefix(const char *key);

  String _json;
  bool _first = true;
  bool _finished = false;
};

class Dashboard
{
public:
  using StatusProvider = String (*)();
  using SkyProvider = String (*)();
  using TrackProvider = String (*)(uint32_t sinceSequence);
  using TrackResetHandler = void (*)();

  Dashboard();
  bool begin(const char *roleName,
             StatusProvider provider,
             SkyProvider skyProvider = nullptr,
             TrackProvider trackProvider = nullptr,
             TrackResetHandler trackResetHandler = nullptr);
  void handle();

  const String &ssid() const { return _ssid; }
#if defined(RTK_BASE_FIRMWARE)
  void setUpdateAllowed(bool (*allowed)()) { _updateAllowed = allowed; }
  void protectCapture(bool (*active)(), void (*cooperate)()) { _server.setCaptureGuard(active); _server.setCooperate(cooperate); }
  WebServer &server() { return _server; }
#endif
  String ipAddress() const { return WiFi.softAPIP().toString(); }
  uint8_t clientCount() const { return WiFi.softAPgetStationNum(); }
  bool started() const { return _started; }

  static String uptimeText(uint32_t uptimeMs);
  static String ageText(uint32_t lastEventMs, uint32_t nowMs);

private:
#if defined(RTK_BASE_FIRMWARE)
  bool (*_updateAllowed)() = nullptr;
#endif
#if defined(RTK_BASE_FIRMWARE)
  CaptureWebServer _server;
#else
  WebServer _server;
#endif
  String _ssid;
  StatusProvider _provider = nullptr;
  SkyProvider _skyProvider = nullptr;
  TrackProvider _trackProvider = nullptr;
  TrackResetHandler _trackResetHandler = nullptr;
  bool _started = false;
  bool _updateFailed = false;
  bool _updateIdentityFound = false;
  bool _restartPending = false;
  size_t _updateBytes = 0;
  size_t _updateIdentityMatched = 0;
  uint32_t _restartAtMs = 0;
  String _updateError;
};
