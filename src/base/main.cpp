#include <Arduino.h>
#include "AppConfig.h"
#include "Dashboard.h"
#include "RtcmTransport.h"
#include "UbxGnss.h"
#include "SdSurvey.h"
#include "SurveyAssets.h"
#include "SurveyTime.h"
#include "BasePositionStore.h"

#include <RH_RF95.h>
#include <SPI.h>

namespace
{
HardwareSerial gnssSerial(2);
ubx::GnssUart gnss(gnssSerial);
RH_RF95 radio(appcfg::kLoRaNssPin, appcfg::kLoRaDio0Pin);
Dashboard dashboard;
SdSurvey opusSurvey;
SurveyTime surveyTime;
uint32_t surveyInitialUbxErrors = 0;
volatile uint32_t surveyUartErrors = 0;
uint32_t surveyInitialUartErrors = 0;
uint32_t surveyRecoveryAttempts = 0;

constexpr size_t kMaxSkySatellites = 128;

struct SatelliteView
{
  uint8_t gnssId = 0;
  uint8_t svId = 0;
  uint8_t cnoDbHz = 0;
  int8_t elevationDeg = 0;
  int16_t azimuthDeg = 0;
  bool used = false;
};

struct SignalBandStatus
{
  uint16_t codeLocked = 0;
  uint16_t carrierLocked = 0;
  uint16_t carrierUsed = 0;
  uint32_t cnoSum = 0;
};

struct RfBandStatus
{
  bool seen = false;
  uint16_t noisePerMs = 0;
  uint16_t agcCount = 0;
  uint8_t cwSuppression = 0;
  uint8_t jammingState = 0;
};

// Retained only for this ESP32 boot. It lets a receiver/UART recovery reapply
// an already accepted base coordinate without saving a possibly stale antenna
// position to X20P flash or starting another five-minute survey.
struct FixedBasePosition
{
  bool available = false;
  bool fromTimeout = false;
  int32_t xCm = 0;
  int32_t yCm = 0;
  int32_t zCm = 0;
  int8_t xHp = 0;
  int8_t yHp = 0;
  int8_t zHp = 0;
  uint32_t accuracy01Mm = 0;
  uint32_t observations = 0;
  uint32_t surveyDurationS = 0;
};

struct PendingRtcmFrame
{
  bool pending = false;
  uint16_t messageType = 0;
  uint16_t length = 0;
  uint32_t queuedMs = 0;
  uint8_t data[rtcmradio::kMaxRtcmFrameBytes] = {};
};

struct BaseStatus
{
  bool radioReady = false;
  bool gnssConnected = false;
  bool gnssConfigured = false;
  String configError = "Not attempted";
  uint32_t lastUbxMs = 0;
  uint32_t lastNavigationUbxMs = 0;
  uint32_t gnssConfiguredAtMs = 0;
  bool navigationSeenSinceConfig = false;
  uint8_t silentConfigRetries = 0;
  uint32_t receiverResetCount = 0;

  bool surveySeen = false;
  bool surveyActive = false;
  bool surveyValid = false;
  uint32_t surveyDurationS = 0;
  uint32_t surveyObservations = 0;
  float surveyMeanAccuracyM = 0.0F;
  uint32_t surveyMeanAccuracy01Mm = 0;
  uint32_t lastSurveyMs = 0;
  uint32_t surveyHostStartedMs = 0;
  int32_t surveyMeanXCm = 0;
  int32_t surveyMeanYCm = 0;
  int32_t surveyMeanZCm = 0;
  int8_t surveyMeanXHp = 0;
  int8_t surveyMeanYHp = 0;
  int8_t surveyMeanZHp = 0;
  bool surveyMeanUsable = false;
  bool surveyTimeoutReached = false;
  bool fixedFallbackPending = false;
  bool fixedFallbackInProgress = false;
  bool fixedModeActive = false;
  bool forcedFixed = false;
  uint8_t fixedFallbackAttempts = 0;
  uint32_t nextFixedFallbackAttemptMs = 0;
  String fixedFallbackError;

  bool poseValid = false;
  double latitudeDeg = 0.0;
  double longitudeDeg = 0.0;
  double ellipsoidHeightM = 0.0;
  uint32_t lastPositionMs = 0;

  bool pvtSeen = false;
  bool fixOk = false;
  uint8_t fixType = 0;
  uint8_t satellitesUsed = 0;
  float horizontalAccuracyM = 0.0F;
  float verticalAccuracyM = 0.0F;
  float positionDop = 0.0F;

  SatelliteView satellites[kMaxSkySatellites] = {};
  uint8_t satelliteCount = 0;
  uint32_t lastSatelliteMs = 0;
  SignalBandStatus signalBands[4] = {};
  uint16_t signalRecords = 0;
  uint32_t lastSignalMs = 0;

  RfBandStatus rfBands[3] = {};
  uint8_t antennaStatus = 0;
  uint8_t antennaPower = 0;
  uint32_t lastRfMs = 0;

  bool systemSeen = false;
  uint8_t bootType = 0;
  uint8_t cpuLoadPercent = 0;
  uint8_t memoryUsagePercent = 0;
  uint8_t ioUsagePercent = 0;
  uint32_t receiverRuntimeS = 0;
  uint16_t warningCount = 0;
  uint16_t errorCount = 0;

  uint16_t nextFrameId = 0;
  uint16_t lastRtcmType = 0;
  uint32_t lastRtcmSourceMs = 0;
  uint32_t lastSourceReferenceMs = 0;
  bool referenceGateOpen = false;
  uint32_t rtcmFramesGenerated = 0;
  uint32_t rtcmBytesGenerated = 0;
  uint32_t rtcm1005Generated = 0;
  uint32_t rtcm1074Generated = 0;
  uint32_t rtcm1084Generated = 0;
  uint32_t rtcm1094Generated = 0;
  uint32_t rtcm1124Generated = 0;
  uint32_t rtcm1230Generated = 0;
  uint32_t lastRtcmMs = 0;
  uint32_t lastRtcmSentByTypeMs[rtcmradio::kTrackedRtcmTypeCount] = {};
  uint32_t lastReferenceMs = 0;
  uint32_t rtcmFramesSent = 0;
  uint32_t rtcmBytesSent = 0;
  uint32_t rtcmFramesDropped = 0;
  uint32_t staleRtcmFramesDiscarded = 0;
  uint8_t rtcmQueueDepth = 0;
  uint8_t rtcmQueueHighWater = 0;
  uint16_t gnssUartBacklogBytes = 0;
  uint16_t gnssUartBacklogHighWater = 0;
  uint32_t radioPacketsSent = 0;
  uint32_t radioSendFailures = 0;
  uint32_t txMetricWindowStartedMs = 0;
  uint32_t txBusyWindowMs = 0;
  uint32_t txPacketsWindow = 0;
  float txUtilizationPercent = 0.0F;
  float txPacketsPerSecond = 0.0F;
} status;

FixedBasePosition retainedBase;
FixedBasePosition pendingFallbackPosition;
FixedBasePosition naturalFallbackOverride;
baseposition::Settings savedPosition;
baseposition::Store positionStore;
bool positionSettingsSaved = false;
bool positionStorageError = false;
PendingRtcmFrame pendingRtcm[rtcmradio::kTrackedRtcmTypeCount];
uint8_t nextPendingRtcmIndex = 0;

uint32_t nextGnssAttemptMs = 0;
uint32_t lastStatsPrintMs = 0;

bool basePositionReady()
{
  return status.gnssConfigured && !positionStorageError &&
         !status.fixedFallbackPending && !status.fixedFallbackInProgress &&
         (status.surveyValid || status.fixedModeActive);
}

bool specifiedPositionSelected()
{
  return savedPosition.mode == baseposition::Mode::Fixed;
}

void selectSavedPosition()
{
  retainedBase = {};
  pendingFallbackPosition = {};
  naturalFallbackOverride = {};
  if (!specifiedPositionSelected()) return;
  retainedBase.available = true;
  retainedBase.xCm = savedPosition.cm[0];
  retainedBase.yCm = savedPosition.cm[1];
  retainedBase.zCm = savedPosition.cm[2];
  retainedBase.xHp = savedPosition.hp[0];
  retainedBase.yHp = savedPosition.hp[1];
  retainedBase.zHp = savedPosition.hp[2];
  retainedBase.accuracy01Mm = savedPosition.accuracy01Mm;
}

void pulseActivityLed()
{
  digitalWrite(appcfg::kBaseActivityLedPin, HIGH);
  delay(appcfg::kBaseActivityLedPulseMs);
  digitalWrite(appcfg::kBaseActivityLedPin, LOW);
}

bool usableSurveyMean()
{
  if (status.surveyObservations == 0 || status.surveyMeanAccuracy01Mm == 0 ||
      status.surveyMeanAccuracy01Mm == UINT32_MAX ||
      status.surveyMeanXHp < -99 || status.surveyMeanXHp > 99 ||
      status.surveyMeanYHp < -99 || status.surveyMeanYHp > 99 ||
      status.surveyMeanZHp < -99 || status.surveyMeanZHp > 99)
    return false;

  const double x = status.surveyMeanXCm * 0.01 + status.surveyMeanXHp * 0.0001;
  const double y = status.surveyMeanYCm * 0.01 + status.surveyMeanYHp * 0.0001;
  const double z = status.surveyMeanZCm * 0.01 + status.surveyMeanZHp * 0.0001;
  const double radius = sqrt(x * x + y * y + z * z);
  return isfinite(radius) && radius > 5000000.0 && radius < 7000000.0;
}

int8_t signalBandIndex(uint8_t gnssId, uint8_t signalId)
{
  switch (gnssId)
  {
  case 0: // GPS
    if (signalId == 0)
      return 0;
    if (signalId == 3 || signalId == 4)
      return 1;
    if (signalId == 6 || signalId == 7)
      return 2;
    break;
  case 1: // SBAS
    return signalId == 0 ? 0 : -1;
  case 2: // Galileo: E1, E5b, E5a, E6
    if (signalId == 0 || signalId == 1)
      return 0;
    if (signalId == 5 || signalId == 6)
      return 1;
    if (signalId == 3 || signalId == 4)
      return 2;
    if (signalId == 8 || signalId == 9 || signalId == 10)
      return 3;
    break;
  case 3: // BeiDou: B1, B2I, B2a, B3I
    if (signalId == 0 || signalId == 1 || signalId == 5 || signalId == 6)
      return 0;
    if (signalId == 2 || signalId == 3)
      return 1;
    if (signalId == 7 || signalId == 8)
      return 2;
    if (signalId == 4 || signalId == 10)
      return 3;
    break;
  case 5: // QZSS
    if (signalId == 0 || signalId == 1 || signalId == 12)
      return 0;
    if (signalId == 4 || signalId == 5)
      return 1;
    if (signalId == 8 || signalId == 9)
      return 2;
    break;
  case 6: // GLONASS
    if (signalId == 0)
      return 0;
    if (signalId == 2)
      return 1;
    break;
  case 7: // NavIC
    return signalId == 0 ? 2 : -1;
  }
  return -1;
}

void ecefToGeodetic(double x, double y, double z, double &latitude, double &longitude, double &height)
{
  constexpr double semiMajorAxis = 6378137.0;
  constexpr double eccentricitySquared = 6.6943799901413165e-3;

  const double horizontal = sqrt(x * x + y * y);
  if (horizontal < 0.000001)
  {
    longitude = 0;
    latitude = z < 0 ? -90 : 90;
    height = fabs(z) - semiMajorAxis * sqrt(1.0 - eccentricitySquared);
    return;
  }
  longitude = atan2(y, x);
  latitude = atan2(z, horizontal * (1.0 - eccentricitySquared));
  height = 0.0;

  for (uint8_t iteration = 0; iteration < 8; ++iteration)
  {
    const double sinLatitude = sin(latitude);
    const double radius = semiMajorAxis /
                          sqrt(1.0 - eccentricitySquared * sinLatitude * sinLatitude);
    height = horizontal / cos(latitude) - radius;
    latitude = atan2(z, horizontal * (1.0 - eccentricitySquared * radius / (radius + height)));
  }

  latitude *= 180.0 / PI;
  longitude *= 180.0 / PI;
}

FixedBasePosition currentSurveyPosition(bool fromTimeout)
{
  FixedBasePosition position;
  position.available = true;
  position.fromTimeout = fromTimeout;
  position.xCm = status.surveyMeanXCm;
  position.yCm = status.surveyMeanYCm;
  position.zCm = status.surveyMeanZCm;
  position.xHp = status.surveyMeanXHp;
  position.yHp = status.surveyMeanYHp;
  position.zHp = status.surveyMeanZHp;
  position.accuracy01Mm = status.surveyMeanAccuracy01Mm;
  position.observations = status.surveyObservations;
  position.surveyDurationS = status.surveyDurationS;
  return position;
}

void restorePositionStatus(const FixedBasePosition &position)
{
  status.surveySeen = !specifiedPositionSelected();
  status.surveyActive = false;
  status.surveyValid = !specifiedPositionSelected() && !position.fromTimeout;
  status.surveyDurationS = position.surveyDurationS;
  status.surveyObservations = position.observations;
  status.surveyMeanXCm = position.xCm;
  status.surveyMeanYCm = position.yCm;
  status.surveyMeanZCm = position.zCm;
  status.surveyMeanXHp = position.xHp;
  status.surveyMeanYHp = position.yHp;
  status.surveyMeanZHp = position.zHp;
  status.surveyMeanAccuracy01Mm = position.accuracy01Mm;
  status.surveyMeanAccuracyM = position.accuracy01Mm * 0.0001F;
  status.surveyMeanUsable = true;
  status.fixedModeActive = true;
  status.forcedFixed = position.fromTimeout;
  status.surveyTimeoutReached = position.fromTimeout;

  const double xM = position.xCm * 0.01 + position.xHp * 0.0001;
  const double yM = position.yCm * 0.01 + position.yHp * 0.0001;
  const double zM = position.zCm * 0.01 + position.zHp * 0.0001;
  ecefToGeodetic(xM, yM, zM,
                 status.latitudeDeg,
                 status.longitudeDeg,
                 status.ellipsoidHeightM);
  status.poseValid = isfinite(status.latitudeDeg) && isfinite(status.longitudeDeg) &&
                     isfinite(status.ellipsoidHeightM);
  status.lastPositionMs = millis();
}

bool sendRtcmOverLoRa(const uint8_t *frame, uint16_t frameLength)
{
  if (!status.radioReady)
  {
    ++status.rtcmFramesDropped;
    return false;
  }

  const uint8_t count = rtcmradio::fragmentCount(frameLength);
  if (count == 0 || count > rtcmradio::kMaxFragments)
  {
    ++status.rtcmFramesDropped;
    return false;
  }

  const uint16_t frameId = status.nextFrameId++;
  bool allSent = true;
  for (uint8_t index = 0; index < count; ++index)
  {
    uint8_t packet[rtcmradio::kMaxRadioPacketBytes];
    const uint8_t packetLength =
        rtcmradio::encodeFragment(packet, frameId, frame, frameLength, index);
    radio.setHeaderId(static_cast<uint8_t>(frameId));

    const uint32_t txStartedMs = millis();
    if (status.txMetricWindowStartedMs == 0)
      status.txMetricWindowStartedMs = txStartedMs;
    const bool queued = packetLength != 0 && radio.send(packet, packetLength);
    if (queued)
      pulseActivityLed();

    const bool packetSent = queued && radio.waitPacketSent(1500);
    status.txBusyWindowMs += static_cast<uint32_t>(millis() - txStartedMs);
    if (!packetSent)
    {
      allSent = false;
      ++status.radioSendFailures;
      // Do not call send again while RadioHead may still believe it is in TX;
      // send() begins with an unbounded waitPacketSent(). A reboot is the safe
      // recovery path for a lost DIO0 / TX_DONE interrupt on this test firmware.
      status.radioReady = false;
      break;
    }
    else
    {
      ++status.radioPacketsSent;
      ++status.txPacketsWindow;
    }

    // A long RTCM frame spans several packets. Keep the local status page alive
    // between packets while the transmitter is otherwise blocking.
    dashboard.handle();
    if (!basePositionReady() || opusSurvey.recordingBusy()) { allSent = false; break; }
    yield();
    if (index + 1 < count)
      delay(appcfg::kLoRaInterPacketGuardMs);
  }

  if (allSent)
  {
    ++status.rtcmFramesSent;
    status.rtcmBytesSent += frameLength;
    status.lastRtcmMs = millis();
  }
  else
  {
    ++status.rtcmFramesDropped;
  }
  return allSent;
}

void queueLatestRtcm(uint16_t messageType, const uint8_t *frame, uint16_t frameLength)
{
  const int8_t trackedIndex = rtcmradio::trackedRtcmIndex(messageType);
  if (trackedIndex < 0 || frame == nullptr || frameLength > rtcmradio::kMaxRtcmFrameBytes)
    return;

  PendingRtcmFrame &slot = pendingRtcm[trackedIndex];
  if (slot.pending)
  {
    ++status.staleRtcmFramesDiscarded;
  }
  else
  {
    ++status.rtcmQueueDepth;
    status.rtcmQueueHighWater = max(status.rtcmQueueHighWater, status.rtcmQueueDepth);
  }

  slot.pending = true;
  slot.messageType = messageType;
  slot.length = frameLength;
  slot.queuedMs = millis();
  memcpy(slot.data, frame, frameLength);
}

void sendNextPendingRtcm()
{
  if (opusSurvey.recordingBusy() || !basePositionReady()) return;
  if (!status.radioReady || status.rtcmQueueDepth == 0)
    return;

  int8_t selectedIndex = -1;
  if (status.lastReferenceMs == 0 && pendingRtcm[rtcmradio::kRtcm1005Index].pending)
  {
    selectedIndex = rtcmradio::kRtcm1005Index;
  }
  else
  {
    const uint32_t now = millis();
    for (uint8_t attempt = 0; attempt < rtcmradio::kTrackedRtcmTypeCount; ++attempt)
    {
      const uint8_t index = nextPendingRtcmIndex;
      nextPendingRtcmIndex = (nextPendingRtcmIndex + 1) % rtcmradio::kTrackedRtcmTypeCount;
      PendingRtcmFrame &slot = pendingRtcm[index];
      if (!slot.pending)
        continue;

      const bool slowMessage = index == rtcmradio::kRtcm1005Index ||
                               index == rtcmradio::kRtcm1230Index;
      const uint32_t maxQueueAgeMs = slowMessage ? 15000UL : 2000UL;
      if (static_cast<uint32_t>(now - slot.queuedMs) > maxQueueAgeMs)
      {
        slot.pending = false;
        --status.rtcmQueueDepth;
        ++status.staleRtcmFramesDiscarded;
        ++status.rtcmFramesDropped;
        continue;
      }
      selectedIndex = index;
      break;
    }
  }

  if (selectedIndex < 0)
    return;

  PendingRtcmFrame &slot = pendingRtcm[selectedIndex];
  const uint16_t messageType = slot.messageType;
  const bool sent = sendRtcmOverLoRa(slot.data, slot.length);
  // The HTTP handler between radio fragments may start a capture and clear
  // this queue. Do not decrement it again after returning from that handler.
  if (slot.pending) { slot.pending = false; --status.rtcmQueueDepth; }

  if (sent)
  {
    status.lastRtcmSentByTypeMs[selectedIndex] = status.lastRtcmMs;
    if (messageType == 1005)
      status.lastReferenceMs = status.lastRtcmMs;
  }
  Serial.printf("RTCM %u (%u bytes) -> LoRa %s\n",
                messageType,
                slot.length,
                sent ? "ok" : "failed");
}

void updateLinkMetrics()
{
  const uint32_t now = millis();
  if (status.txMetricWindowStartedMs == 0)
    status.txMetricWindowStartedMs = now;
  const uint32_t elapsedMs = static_cast<uint32_t>(now - status.txMetricWindowStartedMs);
  if (elapsedMs < 5000)
    return;

  status.txUtilizationPercent = 100.0F * status.txBusyWindowMs / elapsedMs;
  status.txPacketsPerSecond = 1000.0F * status.txPacketsWindow / elapsedMs;
  status.txMetricWindowStartedMs = now;
  status.txBusyWindowMs = 0;
  status.txPacketsWindow = 0;
}

void handleRtcm(void *, const uint8_t *frame, uint16_t frameLength)
{
  if (opusSurvey.recordingBusy()) return;
  status.lastRtcmType = rtcmradio::messageType(frame, frameLength);
  status.lastRtcmSourceMs = millis();
  ++status.rtcmFramesGenerated;
  status.rtcmBytesGenerated += frameLength;
  switch (status.lastRtcmType)
  {
  case 1005:
    ++status.rtcm1005Generated;
    break;
  case 1074:
    ++status.rtcm1074Generated;
    break;
  case 1084:
    ++status.rtcm1084Generated;
    break;
  case 1094:
    ++status.rtcm1094Generated;
    break;
  case 1124:
    ++status.rtcm1124Generated;
    break;
  case 1230:
    ++status.rtcm1230Generated;
    break;
  }
  if (status.lastRtcmType == 1005)
    status.lastSourceReferenceMs = status.lastRtcmSourceMs;

  // X20P observation messages can appear before time mode has a valid base
  // position. Never forward them until survey-in succeeds (or the five-minute
  // fallback has locked a fixed ECEF coordinate), and wait for the first 1005
  // before forwarding any following MSM observations.
  if (!basePositionReady())
    return;

  // A 1005 observed before NAV-SVIN(valid) is useful for diagnostics but must
  // not unlock MSM forwarding. Open the gate only once the base pose is ready.
  if (status.lastRtcmType == 1005)
    status.referenceGateOpen = true;
  else if (!status.referenceGateOpen)
    return;

  // In survey/dashboard-only mode, the receiver-side counters above still
  // prove RTCM generation without touching the disconnected radio's SPI pins.
  if (!appcfg::kBaseLoRaEnabled)
    return;

  queueLatestRtcm(status.lastRtcmType, frame, frameLength);
}

void updateSurveyStatus(const uint8_t *payload)
{
  // Ignore stale survey reports while changing mode, and all NAV-SVIN data
  // when a user-specified coordinate is selected. Never replace that setting.
  if (!status.gnssConfigured || positionStorageError || specifiedPositionSelected()) return;
  const uint32_t now = millis();

  // NAV-SVIN is inactive in fixed mode and may contain zeros. Keep the exact
  // retained fixed coordinate visible instead of overwriting it.
  if (status.fixedModeActive)
  {
    status.lastSurveyMs = now;
    return;
  }

  status.surveySeen = true;
  status.surveyDurationS = ubx::readU4(payload + 8);
  status.surveyMeanXCm = ubx::readI4(payload + 12);
  status.surveyMeanYCm = ubx::readI4(payload + 16);
  status.surveyMeanZCm = ubx::readI4(payload + 20);
  status.surveyMeanXHp = static_cast<int8_t>(payload[24]);
  status.surveyMeanYHp = static_cast<int8_t>(payload[25]);
  status.surveyMeanZHp = static_cast<int8_t>(payload[26]);
  status.surveyMeanAccuracy01Mm = ubx::readU4(payload + 28);
  status.surveyMeanAccuracyM = status.surveyMeanAccuracy01Mm * 0.0001F;
  status.surveyObservations = ubx::readU4(payload + 32);
  status.surveyValid = payload[36] != 0;
  status.surveyActive = payload[37] != 0;
  status.lastSurveyMs = now;
  status.surveyMeanUsable = usableSurveyMean();

  if (status.surveyActive && status.surveyHostStartedMs == 0)
    status.surveyHostStartedMs = now;

  // A final receiver epoch can satisfy the accuracy target after the timeout
  // was queued but before loop() applies fixed mode. Prefer the receiver's
  // normal valid survey result in that race.
  if (status.surveyValid && status.surveyMeanUsable)
  {
    const FixedBasePosition naturalPosition = currentSurveyPosition(false);
    if (status.fixedFallbackInProgress)
    {
      // The command currently in flight may contain an older timeout sample.
      // Reapply this receiver-accepted pose before declaring fixed mode ready.
      naturalFallbackOverride = naturalPosition;
    }
    else if (pendingFallbackPosition.available)
    {
      // The previous ACK may have been lost. Keep the transition pending and
      // make the natural survey result the exact pose used by the retry.
      pendingFallbackPosition = naturalPosition;
      status.fixedFallbackPending = true;
    }
    else
    {
      retainedBase = naturalPosition;
      pendingFallbackPosition = {};
      naturalFallbackOverride = {};
      status.fixedFallbackPending = false;
      status.surveyTimeoutReached = false;
    }
  }

  const bool hostTimedOut = status.surveyHostStartedMs != 0 &&
                            static_cast<uint32_t>(now - status.surveyHostStartedMs) >=
                                appcfg::kSurveyMaxSeconds * 1000UL;
  if (status.surveyActive && !status.surveyValid &&
      (status.surveyDurationS >= appcfg::kSurveyMaxSeconds || hostTimedOut))
  {
    status.surveyTimeoutReached = true;
    if (status.surveyMeanUsable)
      status.fixedFallbackPending = true;
  }

  const double ecefX = status.surveyMeanXCm * 0.01 + status.surveyMeanXHp * 0.0001;
  const double ecefY = status.surveyMeanYCm * 0.01 + status.surveyMeanYHp * 0.0001;
  const double ecefZ = status.surveyMeanZCm * 0.01 + status.surveyMeanZHp * 0.0001;
  if (status.surveyMeanUsable)
  {
    ecefToGeodetic(ecefX,
                   ecefY,
                   ecefZ,
                   status.latitudeDeg,
                   status.longitudeDeg,
                   status.ellipsoidHeightM);
    status.poseValid = isfinite(status.latitudeDeg) && isfinite(status.longitudeDeg) &&
                       isfinite(status.ellipsoidHeightM);
    status.lastPositionMs = now;
  }
}

void updatePvtStatus(const uint8_t *payload)
{
  surveyTime.update(payload, 92, millis());
  status.pvtSeen = true;
  status.fixType = payload[20];
  status.fixOk = (payload[21] & 0x01) != 0;
  status.satellitesUsed = payload[23];
  status.horizontalAccuracyM = ubx::readU4(payload + 40) * 0.001F;
  status.verticalAccuracyM = ubx::readU4(payload + 44) * 0.001F;
  status.positionDop = ubx::readU2(payload + 76) * 0.01F;

  // PVT gives a provisional dashboard location until NAV-SVIN has a usable
  // averaged ECEF mean. It is never used for the fixed-base fallback.
  if (!status.surveyMeanUsable)
  {
    status.longitudeDeg = ubx::readI4(payload + 24) * 1e-7;
    status.latitudeDeg = ubx::readI4(payload + 28) * 1e-7;
    status.ellipsoidHeightM = ubx::readI4(payload + 32) * 0.001;
    status.poseValid = status.fixOk && status.fixType >= 2 && status.fixType <= 4;
    status.lastPositionMs = millis();
  }
}

void updateSatelliteStatus(const uint8_t *payload, uint16_t payloadLength)
{
  const size_t availableBlocks = payloadLength >= 8 ? (payloadLength - 8) / 12 : 0;
  const size_t reportedBlocks = payload[5];
  const size_t count = min(min(availableBlocks, reportedBlocks), kMaxSkySatellites);
  status.satelliteCount = static_cast<uint8_t>(count);
  for (size_t index = 0; index < count; ++index)
  {
    const uint8_t *block = payload + 8 + index * 12;
    SatelliteView &satellite = status.satellites[index];
    satellite.gnssId = block[0];
    satellite.svId = block[1];
    satellite.cnoDbHz = block[2];
    satellite.elevationDeg = static_cast<int8_t>(block[3]);
    satellite.azimuthDeg = ubx::readI2(block + 4);
    satellite.used = (ubx::readU4(block + 8) & (1UL << 3)) != 0;
  }
  status.lastSatelliteMs = millis();
}

void updateSignalStatus(const uint8_t *payload, uint16_t payloadLength)
{
  for (SignalBandStatus &band : status.signalBands)
    band = {};

  const size_t availableBlocks = payloadLength >= 8 ? (payloadLength - 8) / 16 : 0;
  const size_t reportedBlocks = payload[5];
  const size_t count = reportedBlocks < availableBlocks ? reportedBlocks : availableBlocks;
  status.signalRecords = static_cast<uint16_t>(count);
  for (size_t index = 0; index < count; ++index)
  {
    const uint8_t *block = payload + 8 + index * 16;
    const int8_t bandIndex = signalBandIndex(block[0], block[2]);
    const uint8_t quality = block[7];
    if (bandIndex < 0 || quality < 4 || quality > 7)
      continue;

    SignalBandStatus &band = status.signalBands[bandIndex];
    // NAV-SIG quality 4 has code lock; 5..7 also have carrier lock.
    // crUsed describes navigation use, independently of raw phase availability.
    ++band.codeLocked;
    if (quality >= 5)
      ++band.carrierLocked;
    band.cnoSum += block[6];
    const uint16_t flags = ubx::readU2(block + 10);
    if ((flags & (1U << 4)) != 0)
      ++band.carrierUsed;
  }
  status.lastSignalMs = millis();
}

void updateRfStatus(const uint8_t *payload, uint16_t payloadLength)
{
  for (RfBandStatus &band : status.rfBands)
    band = {};

  const size_t availableBlocks = payloadLength >= 4 ? (payloadLength - 4) / 24 : 0;
  const size_t reportedBlocks = payload[1];
  const size_t count = reportedBlocks < availableBlocks ? reportedBlocks : availableBlocks;
  for (size_t index = 0; index < count; ++index)
  {
    const uint8_t *block = payload + 4 + index * 24;
    const uint8_t gnssBand = block[21];
    const int8_t bandIndex = gnssBand == 1 ? 0 : (gnssBand == 2 ? 1 : (gnssBand == 4 ? 2 : -1));
    if (bandIndex >= 0)
    {
      RfBandStatus &band = status.rfBands[bandIndex];
      band.seen = true;
      band.jammingState = block[1] & 0x03;
      band.noisePerMs = ubx::readU2(block + 12);
      band.agcCount = ubx::readU2(block + 14);
      band.cwSuppression = block[16];
    }
    if (index == 0)
    {
      status.antennaStatus = block[2];
      status.antennaPower = block[3];
    }
  }
  status.lastRfMs = millis();
}

void updateSystemStatus(const uint8_t *payload)
{
  status.systemSeen = true;
  status.bootType = payload[1];
  status.cpuLoadPercent = payload[2];
  status.memoryUsagePercent = payload[4];
  status.ioUsagePercent = payload[6];
  status.receiverRuntimeS = ubx::readU4(payload + 8);
  status.warningCount = ubx::readU2(payload + 14);
  status.errorCount = ubx::readU2(payload + 16);
}

void handleUbx(void *,
               uint8_t messageClass,
               uint8_t messageId,
               const uint8_t *payload,
               uint16_t payloadLength)
{
  opusSurvey.message(messageClass, messageId, payload, payloadLength);
  if (messageClass == 2 && messageId == 0x15 && payloadLength >= 16)
    surveyRecoveryAttempts = 0;
  status.gnssConnected = true;
  status.lastUbxMs = millis();
  if (messageClass == ubx::kClassNav)
  {
    status.lastNavigationUbxMs = status.lastUbxMs;
    status.navigationSeenSinceConfig = true;
    status.silentConfigRetries = 0;
  }

  if (messageClass == ubx::kClassNav && messageId == ubx::kIdNavSvin && payloadLength >= 40)
    updateSurveyStatus(payload);
  else if (messageClass == ubx::kClassNav && messageId == ubx::kIdNavPvt && payloadLength >= 92)
    updatePvtStatus(payload);
  else if (messageClass == ubx::kClassNav && messageId == ubx::kIdNavSat && payloadLength >= 8)
    updateSatelliteStatus(payload, payloadLength);
  else if (messageClass == ubx::kClassNav && messageId == ubx::kIdNavSig && payloadLength >= 8)
    updateSignalStatus(payload, payloadLength);
  else if (messageClass == ubx::kClassMon && messageId == ubx::kIdMonRf && payloadLength >= 4)
    updateRfStatus(payload, payloadLength);
  else if (messageClass == ubx::kClassMon && messageId == ubx::kIdMonSys && payloadLength >= 24)
    updateSystemStatus(payload);
}

bool configureRadio()
{
  SPI.begin(appcfg::kLoRaSckPin,
            appcfg::kLoRaMisoPin,
            appcfg::kLoRaMosiPin,
            appcfg::kLoRaNssPin);

  // SX1276 NRESET is active-low. Start from a known state before RadioHead
  // probes the LoRa-mode register over SPI.
  pinMode(appcfg::kLoRaResetPin, OUTPUT);
  digitalWrite(appcfg::kLoRaResetPin, HIGH);
  delay(10);
  digitalWrite(appcfg::kLoRaResetPin, LOW);
  delay(10);
  digitalWrite(appcfg::kLoRaResetPin, HIGH);
  delay(10);

  if (!radio.init())
    return false;
  if (!radio.setFrequency(appcfg::kLoRaFrequencyMHz))
    return false;
  radio.setSignalBandwidth(appcfg::kLoRaSignalBandwidthHz);
  radio.setSpreadingFactor(appcfg::kLoRaSpreadingFactor);
  radio.setCodingRate4(appcfg::kLoRaCodingRateDenominator);
  radio.spiWrite(RH_RF95_REG_39_SYNC_WORD, appcfg::kLoRaSyncWord);
  if (radio.spiRead(RH_RF95_REG_39_SYNC_WORD) != appcfg::kLoRaSyncWord)
    return false;
  radio.setTxPower(appcfg::kLoRaTxPowerDbm, appcfg::kLoRaUseRfo);
  if (rtcmradio::kMaxRadioPacketBytes > radio.maxMessageLength())
    return false;

  radio.setThisAddress(rtcmradio::kBaseAddress);
  radio.setHeaderFrom(rtcmradio::kBaseAddress);
  radio.setHeaderTo(rtcmradio::kRoverAddress);
  return true;
}

bool sendSignalConfiguration()
{
  // Match u-blox's recommended SP2 four-constellation configuration on both
  // receivers. MSM4 carries every enabled signal for its constellation.
  const ubx::ConfigItem signals[] = {
      ubx::u1(ubx::key::kSignalPlan, 2),
      ubx::logical(ubx::key::kSignalGpsEnabled, true),
      ubx::logical(ubx::key::kSignalGpsL1CaEnabled, true),
      ubx::logical(ubx::key::kSignalGpsL2CEnabled, true),
      ubx::logical(ubx::key::kSignalGpsL5Enabled, true),
      ubx::logical(ubx::key::kSignalGalEnabled, true),
      ubx::logical(ubx::key::kSignalGalE1Enabled, true),
      ubx::logical(ubx::key::kSignalGalE5AEnabled, true),
      ubx::logical(ubx::key::kSignalGalE5BEnabled, false),
      ubx::logical(ubx::key::kSignalGalE6Enabled, true),
      ubx::logical(ubx::key::kSignalBdsEnabled, true),
      ubx::logical(ubx::key::kSignalBdsB1IEnabled, false),
      ubx::logical(ubx::key::kSignalBdsB1CEnabled, true),
      ubx::logical(ubx::key::kSignalBdsB2IEnabled, false),
      ubx::logical(ubx::key::kSignalBdsB2AEnabled, true),
      ubx::logical(ubx::key::kSignalBdsB3IEnabled, true),
      ubx::logical(ubx::key::kSignalGloEnabled, true),
      ubx::logical(ubx::key::kSignalGloL1Enabled, true),
      ubx::logical(ubx::key::kSignalGloL2Enabled, true),
      ubx::logical(ubx::key::kSignalSbasEnabled, false),
      ubx::logical(ubx::key::kSignalQzssEnabled, false),
      ubx::logical(ubx::key::kSignalNavicEnabled, false)};
  if (!gnss.sendValset(signals, sizeof(signals) / sizeof(signals[0]), 1200))
    return false;

  // CFG-SIGNAL changes may restart the GNSS subsystem after acknowledging.
  delay(650);
  return true;
}

bool sendFixedBasePosition(const FixedBasePosition &position)
{
  const ubx::ConfigItem fixedPosition[] = {
      ubx::u1(ubx::key::kTmodePosType, 0), // ECEF
      ubx::i4(ubx::key::kTmodeEcefX, position.xCm),
      ubx::i4(ubx::key::kTmodeEcefY, position.yCm),
      ubx::i4(ubx::key::kTmodeEcefZ, position.zCm),
      ubx::i1(ubx::key::kTmodeEcefXHp, position.xHp),
      ubx::i1(ubx::key::kTmodeEcefYHp, position.yHp),
      ubx::i1(ubx::key::kTmodeEcefZHp, position.zHp),
      ubx::u4(ubx::key::kTmodeFixedPosAcc, position.accuracy01Mm),
      ubx::u1(ubx::key::kTmodeMode, 2)}; // Apply FIXED last.
  return gnss.sendValset(fixedPosition,
                         sizeof(fixedPosition) / sizeof(fixedPosition[0]),
                         1200);
}

bool sendBaseConfiguration()
{
  if (!sendSignalConfiguration())
    return false;

  // A powered/backup-powered X20P can retain a completed survey through an
  // ESP32 reboot. Disable time mode first so SURVEY_IN really starts anew.
  const ubx::ConfigItem disabled[] = {ubx::u1(ubx::key::kTmodeMode, 0)};
  if (!gnss.sendValset(disabled, 1, 1200)) return false;
  if (!retainedBase.available)
  {
    // Let a full 1 Hz navigation epoch observe DISABLED. Back-to-back ACKed
    // mode writes can otherwise leave the previous survey running on X20P.
    delay(1100);
    gnss.service();
  }

  const ubx::ConfigItem configuration[] = {
      ubx::u4(ubx::key::kUart1Baudrate, appcfg::kGnssRunBaud),
      ubx::logical(ubx::key::kUart1Enabled, true),
      ubx::logical(ubx::key::kUart1InUbx, true),
      ubx::logical(ubx::key::kUart1InNmea, false),
      ubx::logical(ubx::key::kUart1InRtcm3, false),
      ubx::logical(ubx::key::kUart1OutUbx, true),
      ubx::logical(ubx::key::kUart1OutNmea, false),
      ubx::logical(ubx::key::kUart1OutRtcm3, true),
      ubx::u2(ubx::key::kRateMeasurement, 1000),
      ubx::u2(ubx::key::kRateNavigation, 1),
      ubx::u1(ubx::key::kMsgNavPvtUart1, 1),
      ubx::u1(ubx::key::kMsgNavSvinUart1, 1),
      ubx::u1(ubx::key::kMsgNavSatUart1, appcfg::kDiagnosticsRateEpochs),
      ubx::u1(ubx::key::kMsgNavSigUart1, appcfg::kDiagnosticsRateEpochs),
      ubx::u1(ubx::key::kMsgMonRfUart1, appcfg::kDiagnosticsRateEpochs),
      ubx::u1(ubx::key::kMsgMonSysUart1, appcfg::kDiagnosticsRateEpochs),
      ubx::u1(0x209102a5, 0), // RAWX disabled outside a browser survey session
      ubx::u1(0x20910232, 0), // SFRBX disabled outside a browser survey session
      ubx::u1(ubx::key::kMsgRtcm1005Uart1, 10),
      ubx::u1(ubx::key::kMsgRtcm1006Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1074Uart1, 1),
      ubx::u1(ubx::key::kMsgRtcm1077Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1084Uart1, 1),
      ubx::u1(ubx::key::kMsgRtcm1087Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1094Uart1, 1),
      ubx::u1(ubx::key::kMsgRtcm1097Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1124Uart1, 1),
      ubx::u1(ubx::key::kMsgRtcm1127Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1230Uart1, 5)};
  if (!gnss.sendValset(configuration,
                       sizeof(configuration) / sizeof(configuration[0]),
                       1200))
    return false;

  if (retainedBase.available)
    return sendFixedBasePosition(retainedBase);

  const uint32_t accuracyLimit =
      static_cast<uint32_t>(appcfg::kSurveyAccuracyLimitM * 10000.0F + 0.5F);
  const ubx::ConfigItem surveyMode[] = {
      ubx::u4(ubx::key::kTmodeSvinMinDur, appcfg::kSurveyMinSeconds),
      ubx::u4(ubx::key::kTmodeSvinAccLimit, accuracyLimit),
      ubx::u1(ubx::key::kTmodeMode, 1)};
  return gnss.sendValset(surveyMode,
                         sizeof(surveyMode) / sizeof(surveyMode[0]),
                         1200);
}

bool synchronizeGnssBaud(uint32_t targetBaud)
{
  const ubx::ConfigItem probe[] = {ubx::logical(ubx::key::kUart1OutUbx, true)};
  const uint32_t rates[] = {gnss.currentBaud(), targetBaud, 460800,
                           appcfg::kGnssCaptureBaud, appcfg::kGnssRunBaud,
                           appcfg::kGnssFactoryBaud};
  // Two bounded passes recover a lost probe ACK or a lost baud-change command.
  // A successful write alone never establishes synchronization.
  for (uint8_t pass = 0; pass < 2; ++pass)
  {
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i)
    {
      if (rates[i] == 0) continue;
      bool duplicate = false;
      for (size_t j = 0; j < i; ++j) duplicate |= rates[j] == rates[i];
      if (duplicate) continue;
      if (gnss.currentBaud() != rates[i])
        gnss.begin(rates[i], appcfg::kGnssRxPin, appcfg::kGnssTxPin,
                   appcfg::kGnssRxBufferBytes, appcfg::kGnssTxBufferBytes);
      if (!gnss.sendValset(probe, 1, 500)) continue;
      if (rates[i] == targetBaud) return true;
      if (!gnss.changeBaud(targetBaud)) continue;
      if (gnss.sendValset(probe, 1, 500)) return true;
    }
  }
  return false;
}

bool configureOpusLogging(bool enabled)
{
  // Only base UART1 is changed; receiver flash and rover settings are untouched.
  if (enabled && (!status.gnssConfigured || positionStorageError)) return false;
  for (auto &slot : pendingRtcm) slot.pending = false;
  status.rtcmQueueDepth = 0;
  status.referenceGateOpen = false;
  status.lastReferenceMs = 0;
  status.lastRtcmMs = 0;
  status.lastSourceReferenceMs = 0;
  if (enabled)
  {
    gnssSerial.onReceiveError([](hardwareSerial_error_t error) {
      if (error != UART_NO_ERROR) ++surveyUartErrors;
    });
    if (!gnss.changeBaud(appcfg::kGnssCaptureBaud)) return false;
  }
  const ubx::ConfigItem raw[] = {
      ubx::u1(0x209102a5, enabled ? 1 : 0), // CFG-MSGOUT-UBX_RXM_RAWX_UART1
      ubx::u1(0x20910232, enabled ? 1 : 0), // CFG-MSGOUT-UBX_RXM_SFRBX_UART1
  };
  bool ok = gnss.sendValset(raw, sizeof(raw) / sizeof(raw[0]), 1200);
  // A stop can follow a damaged UART frame. Retry this idempotent command
  // while still at the capture baud, allowing the parser to resynchronize.
  for (uint8_t retry = 0; !enabled && !ok && retry < 2; ++retry)
    ok = gnss.sendValset(raw, sizeof(raw) / sizeof(raw[0]), 1200);
  if (enabled && ok)
  {
    // Recording starts only after configuration. A baud transition can leave
    // partial UART frames; do not attribute those to the new recording.
    surveyInitialUbxErrors = gnss.invalidUbxFrames();
    surveyInitialUartErrors = surveyUartErrors;
  }
  if (!enabled)
  {
    const bool baudChanged = gnss.changeBaud(appcfg::kGnssRunBaud);
    // changeBaud() sends without an ACK. Prove the receiver is responding at
    // the restored rate before allowing the ordinary correction path again.
    const ubx::ConfigItem probe[] = {ubx::logical(ubx::key::kUart1OutUbx, true)};
    bool responding = baudChanged && gnss.sendValset(probe, 1, 1200);
    for (uint8_t retry = 0; baudChanged && !responding && retry < 2; ++retry)
      responding = gnss.sendValset(probe, 1, 1200);
    ok = ok && responding;
    if (!ok) status.gnssConfigured = false;
  }
  return ok;
}

bool lockSurveyMeanAsFixedBase()
{
  if (!status.fixedFallbackPending || status.fixedFallbackInProgress)
    return false;

  if (!pendingFallbackPosition.available)
  {
    if (!status.surveyMeanUsable || status.surveyValid || !status.surveyActive)
      return false;
    // Snapshot once. Retries use this exact pose even if the receiver applied
    // FIXED but its ACK was lost and NAV-SVIN subsequently becomes inactive.
    pendingFallbackPosition = currentSurveyPosition(true);
  }

  status.fixedFallbackInProgress = true;
  ++status.fixedFallbackAttempts;
  FixedBasePosition target = pendingFallbackPosition;
  bool acknowledged = false;

  // Usually one transaction is enough. If a naturally valid NAV-SVIN arrives
  // during its ACK wait, run one immediate follow-up so the receiver-approved
  // survey pose wins over the slightly older timeout snapshot.
  for (uint8_t pass = 0; pass < 2; ++pass)
  {
    naturalFallbackOverride = {};
    Serial.printf("Applying %s fixed ECEF pose at %.3f m reported accuracy\n",
                  target.fromTimeout ? "five-minute" : "receiver-accepted",
                  target.accuracy01Mm * 0.0001F);
    acknowledged = sendFixedBasePosition(target);
    if (!naturalFallbackOverride.available)
      break;

    target = naturalFallbackOverride;
    pendingFallbackPosition = target;
    if (pass == 1)
      acknowledged = false; // Retry the newest sample on the next loop pass.
  }

  status.fixedFallbackInProgress = false;
  if (acknowledged)
  {
    retainedBase = target;
    restorePositionStatus(retainedBase);
    pendingFallbackPosition = {};
    naturalFallbackOverride = {};
    status.fixedFallbackPending = false;
    status.fixedFallbackError = "";
    status.lastSourceReferenceMs = 0;
    status.referenceGateOpen = false;
    Serial.println(target.fromTimeout
                       ? "Five-minute fallback fixed position acknowledged"
                       : "Natural survey pose preserved through timeout transition");
    return true;
  }

  pendingFallbackPosition = target;
  status.fixedFallbackPending = true;
  status.fixedFallbackError = "X20P did not ACK the fixed-position transition; retrying the retained pose";
  status.nextFixedFallbackAttemptMs = millis() + appcfg::kGnssRetryMs;
  Serial.println(status.fixedFallbackError);
  return false;
}

void resetSurveySession()
{
  status.poseValid = false;
  status.lastPositionMs = 0;
  status.surveyMeanXCm = status.surveyMeanYCm = status.surveyMeanZCm = 0;
  status.surveyMeanXHp = status.surveyMeanYHp = status.surveyMeanZHp = 0;
  status.surveySeen = false;
  status.surveyActive = false;
  status.surveyValid = false;
  status.surveyDurationS = 0;
  status.surveyObservations = 0;
  status.surveyMeanAccuracyM = 0.0F;
  status.surveyMeanAccuracy01Mm = 0;
  status.lastSurveyMs = 0;
  status.surveyHostStartedMs = 0;
  status.surveyMeanUsable = false;
  status.surveyTimeoutReached = false;
  status.fixedFallbackPending = false;
  status.fixedFallbackInProgress = false;
  status.fixedModeActive = false;
  status.forcedFixed = false;
  status.fixedFallbackAttempts = 0;
  status.nextFixedFallbackAttemptMs = 0;
  status.fixedFallbackError = "";
  status.lastSourceReferenceMs = 0;
  status.referenceGateOpen = false;
  status.lastReferenceMs = 0;
  status.lastRtcmMs = 0;
  status.lastRtcmSourceMs = 0;
  for (auto &age : status.lastRtcmSentByTypeMs) age = 0;
  for (auto &slot : pendingRtcm) slot.pending = false;
  status.rtcmQueueDepth = 0;
  if (!retainedBase.available && pendingFallbackPosition.available)
  {
    status.surveyTimeoutReached = true;
    status.fixedFallbackPending = true;
  }
  naturalFallbackOverride = {};
}

bool configureGnss()
{
  status.gnssConfigured = false;
  resetSurveySession();
  if (positionStorageError)
  {
    status.configError = "Saved base settings could not be verified. Save a position mode to recover.";
    return false;
  }
  status.gnssConfiguredAtMs = 0;
  status.navigationSeenSinceConfig = false;
  status.configError = "Synchronizing GNSS UART baud";
  if (!synchronizeGnssBaud(appcfg::kGnssRunBaud))
  {
    status.gnssConnected = false;
    status.configError = "No receiver ACK at known baud rates; retrying";
    return false;
  }

  if (!sendBaseConfiguration())
  {
    status.configError = "X20P did not ACK base configuration";
    return false;
  }

  status.gnssConnected = true;
  if (retainedBase.available) restorePositionStatus(retainedBase);
  status.gnssConfigured = true;
  status.gnssConfiguredAtMs = millis();
  status.configError = "RAM configuration acknowledged";
  return true;
}

bool getSurveyUtc(char *out, size_t length)
{
  return status.gnssConfigured && !positionStorageError && surveyTime.get(out, length, millis());
}

bool recoverOpusReceiver()
{
  // An ACK alone is not proof of measurements. Escalate repeated RAWX silence
  // to a controlled hot reset; the next recovery probes/reconfigures the UART.
  if (++surveyRecoveryAttempts % 3 == 0)
  {
    if (gnss.controlledReset()) ++status.receiverResetCount;
    status.gnssConfigured = false;
    return false;
  }
  // Try an idempotent repair at the current baud before probing other rates.
  // Keep all counters from this recording, including recovery transitions.
  const ubx::ConfigItem raw[] = {
      ubx::u1(0x209102a5, 1), ubx::u1(0x20910232, 1),
      ubx::u1(ubx::key::kMsgNavPvtUart1, 1)};
  if (status.gnssConfigured && gnss.currentBaud() == appcfg::kGnssCaptureBaud &&
      gnss.sendValset(raw, sizeof(raw) / sizeof(raw[0]), 600)) return true;
  const uint32_t initialFrames = surveyInitialUbxErrors, initialUart = surveyInitialUartErrors;
  const bool recovered = configureGnss() && configureOpusLogging(true);
  surveyInitialUbxErrors = initialFrames;
  surveyInitialUartErrors = initialUart;
  return recovered;
}

void serviceGnssRecovery(uint32_t now)
{
  if (positionStorageError) return;
  // The SD recorder owns RAWX silence/recovery while a capture is in progress.
  if (opusSurvey.recordingBusy()) return;
  if (status.gnssConfigured)
  {
    const bool firstNavigationTimedOut =
        !status.navigationSeenSinceConfig && status.gnssConfiguredAtMs != 0 &&
        static_cast<uint32_t>(now - status.gnssConfiguredAtMs) >
            appcfg::kGnssFirstNavigationTimeoutMs;
    const bool navigationStreamStale =
        status.navigationSeenSinceConfig && status.lastNavigationUbxMs != 0 &&
        static_cast<uint32_t>(now - status.lastNavigationUbxMs) >
            appcfg::kGnssNavigationStaleMs;

    if (firstNavigationTimedOut || navigationStreamStale)
    {
      status.gnssConnected = false;
      status.gnssConfigured = false;

      if (firstNavigationTimedOut)
      {
        if (status.silentConfigRetries < 0xFF)
          ++status.silentConfigRetries;

        if (status.silentConfigRetries >= appcfg::kGnssSilentRetriesBeforeReset)
        {
          if (gnss.controlledReset())
          {
            ++status.receiverResetCount;
            status.silentConfigRetries = 0;
            status.configError = "Receiver silent; controlled reset sent";
            gnss.end();
            nextGnssAttemptMs = now + appcfg::kGnssResetRecoveryMs;
            return;
          }

          status.configError = "Receiver silent; reset command failed";
          nextGnssAttemptMs = now + appcfg::kGnssRetryMs;
          return;
        }

        status.configError = "No navigation data after configuration; retrying";
      }
      else
      {
        status.silentConfigRetries = 0;
        status.configError = "Navigation stream stopped; retrying configuration";
      }

      nextGnssAttemptMs = now;
    }
  }

  if (!status.gnssConfigured &&
      static_cast<int32_t>(now - nextGnssAttemptMs) >= 0)
  {
    configureGnss();
    nextGnssAttemptMs = millis() + appcfg::kGnssRetryMs;
  }
}

String positionSettingsJson()
{
  JsonWriter json(1300);
  json.add("mode", specifiedPositionSelected() ? "fixed" : "survey_in");
  json.add("saved", positionSettingsSaved);
  json.add("storage_error", positionStorageError);
  json.add("has_position", savedPosition.hasPosition != 0);
  json.add("recording", opusSurvey.recordingBusy());
  json.add("applied", status.gnssConfigured && !positionStorageError &&
                     (!specifiedPositionSelected() || status.fixedModeActive));
  json.add("ready", basePositionReady());
  json.add("receiver_status", status.configError);
  json.add("x", savedPosition.hasPosition ? String(baseposition::meters(savedPosition, 0), 4) : "");
  json.add("y", savedPosition.hasPosition ? String(baseposition::meters(savedPosition, 1), 4) : "");
  json.add("z", savedPosition.hasPosition ? String(baseposition::meters(savedPosition, 2), 4) : "");
  double lat = 0, lon = 0, height = 0;
  if (savedPosition.hasPosition)
    ecefToGeodetic(baseposition::meters(savedPosition, 0), baseposition::meters(savedPosition, 1),
                   baseposition::meters(savedPosition, 2), lat, lon, height);
  json.add("latitude", savedPosition.hasPosition ? String(lat, 9) : "");
  json.add("longitude", savedPosition.hasPosition ? String(lon, 9) : "");
  json.add("height", savedPosition.hasPosition ? String(height, 4) : "");
  json.add("accuracy", savedPosition.hasPosition ? String(savedPosition.accuracy01Mm * 0.0001, 4) : "0.2");
  return json.finish();
}

void beginPositionSettings()
{
  WebServer &server = dashboard.server();
  server.on("/base-position", HTTP_GET, [&server]() {
    server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/html", kBasePositionHtml);
  });
  server.on("/base-position.js", HTTP_GET, [&server]() {
    server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/javascript", kBasePositionJs);
  });
  server.on("/api/base-position", HTTP_GET, [&server]() {
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", positionSettingsJson());
  });
  server.on("/api/base-position", HTTP_POST, [&server]() {
    server.sendHeader("Cache-Control", "no-store");
    auto error = [&server](int code, const char *message) {
      JsonWriter json;
      json.add("error", message);
      server.send(code, "application/json", json.finish());
    };
    if (opusSurvey.recordingBusy()) { error(409, "Stop the OPUS recording before changing the base position."); return; }
    baseposition::Settings candidate = savedPosition;
    const String mode = server.arg("mode");
    if (mode == "survey_in") candidate.mode = baseposition::Mode::SurveyIn;
    else if (mode == "fixed")
    {
      double a, b, c, accuracy;
      auto read = [&server](const char *key, double &value) {
        String text = server.arg(key);
        text.trim();
        return baseposition::number(text.c_str(), value);
      };
      const String format = server.arg("format");
      bool ok = read("accuracy", accuracy);
      if (format == "ecef")
        ok = ok && read("x", a) && read("y", b) && read("z", c) &&
             baseposition::fromEcef(a, b, c, accuracy, candidate);
      else if (format == "geodetic")
        ok = ok && read("latitude", a) && read("longitude", b) && read("height", c) &&
             baseposition::fromGeodetic(a, b, c, accuracy, candidate);
      else ok = false;
      if (!ok) { error(400, "Enter a valid antenna position and an accuracy from 0.0001 to 1000 meters. Latitude/longitude must use signed decimal degrees."); return; }
    }
    else { error(400, "Choose survey-in or a specified antenna position."); return; }
    if (!positionStore.save(candidate))
    {
      positionStorageError = true;
      status.gnssConfigured = false;
      resetSurveySession();
      status.configError = "Could not verify saved base settings; corrections paused. Retry saving.";
      error(500, status.configError.c_str());
      return;
    }
    savedPosition = candidate;
    positionSettingsSaved = true;
    positionStorageError = false;
    selectSavedPosition();
    status.gnssConfigured = false;
    resetSurveySession();
    status.configError = "Saved in ESP32; applying receiver configuration";
    nextGnssAttemptMs = millis();
    // Applying in loop(), after this response, also avoids reconfiguring the
    // receiver inside the HTTP servicing between LoRa fragments.
    server.send(202, "application/json", positionSettingsJson());
  });
}

String fixTypeText()
{
  if (!status.pvtSeen)
    return "Waiting";
  switch (status.fixType)
  {
  case 0:
    return "No fix";
  case 1:
    return "Dead reckoning";
  case 2:
    return status.fixOk ? "2D fix" : "2D (invalid)";
  case 3:
    return status.fixOk ? "3D fix" : "3D (invalid)";
  case 4:
    return status.fixOk ? "GNSS + DR" : "GNSS + DR (invalid)";
  case 5:
    return "Time-only fix";
  default:
    return "Unknown";
  }
}

String antennaStatusText()
{
  switch (status.antennaStatus)
  {
  case 0:
    return "Initializing";
  case 1:
    return "Unknown / no supervisor";
  case 2:
    return "OK";
  case 3:
    return "Short circuit";
  case 4:
    return "Open circuit";
  default:
    return "Unknown";
  }
}

String signalBandText(uint8_t index)
{
  if (status.lastSignalMs == 0)
    return "Waiting for NAV-SIG";
  const SignalBandStatus &band = status.signalBands[index];
  const float averageCno = band.codeLocked == 0 ? 0.0F :
                           static_cast<float>(band.cnoSum) / band.codeLocked;
  return String(band.codeLocked) + " code / " + String(band.carrierLocked) +
         " carrier locked / " + String(averageCno, 1) + " dB-Hz avg";
}

String navigationCarrierText()
{
  if (status.lastSignalMs == 0)
    return "Waiting for NAV-SIG";
  return "L1 " + String(status.signalBands[0].carrierUsed) +
         " / L2 " + String(status.signalBands[1].carrierUsed) +
         " / L5 " + String(status.signalBands[2].carrierUsed) +
         " / E6+B3 " + String(status.signalBands[3].carrierUsed);
}

String rfBandText(uint8_t index)
{
  const RfBandStatus &band = status.rfBands[index];
  if (!band.seen)
    return "Waiting for MON-RF";
  const float agcPercent = band.agcCount * (100.0F / 8191.0F);
  return "AGC " + String(agcPercent, 0) + "% / noise " +
         String(band.noisePerMs) + " / CW " + String(band.cwSuppression);
}

String receiverRuntimeText()
{
  if (!status.systemSeen)
    return "--";
  const uint32_t days = status.receiverRuntimeS / 86400UL;
  const uint8_t hours = (status.receiverRuntimeS / 3600UL) % 24;
  const uint8_t minutes = (status.receiverRuntimeS / 60UL) % 60;
  const uint8_t seconds = status.receiverRuntimeS % 60;
  char text[32];
  if (days > 0)
    snprintf(text, sizeof(text), "%lu d %02u:%02u:%02u",
             static_cast<unsigned long>(days), hours, minutes, seconds);
  else
    snprintf(text, sizeof(text), "%02u:%02u:%02u", hours, minutes, seconds);
  return String(text);
}

String skyStatusJson()
{
  const uint32_t now = millis();
  String json;
  json.reserve(6200);
  json = F("{\"age_ms\":");
  if (status.lastSatelliteMs == 0)
    json += F("null");
  else
    json += String(static_cast<uint32_t>(now - status.lastSatelliteMs));
  json += F(",\"satellites\":[");

  bool first = true;
  for (uint8_t index = 0; index < status.satelliteCount; ++index)
  {
    const SatelliteView &satellite = status.satellites[index];
    if (satellite.elevationDeg < 0 || satellite.azimuthDeg < 0 || satellite.azimuthDeg > 360)
      continue;
    if (!first)
      json += ',';
    first = false;
    json += F("{\"g\":");
    json += String(satellite.gnssId);
    json += F(",\"s\":");
    json += String(satellite.svId);
    json += F(",\"e\":");
    json += String(satellite.elevationDeg);
    json += F(",\"a\":");
    json += String(satellite.azimuthDeg);
    json += F(",\"c\":");
    json += String(satellite.cnoDbHz);
    json += F(",\"u\":");
    json += satellite.used ? '1' : '0';
    json += '}';
  }
  json += F("]}");
  return json;
}

String baseStatusJson()
{
  const uint32_t now = millis();
  const bool surveyFresh = status.lastSurveyMs != 0 &&
                           static_cast<uint32_t>(now - status.lastSurveyMs) < 4000;
  const bool correctionsFresh = status.lastRtcmMs != 0 &&
                                static_cast<uint32_t>(now - status.lastRtcmMs) < 5000;
  const bool referenceFresh = status.lastReferenceMs != 0 &&
                              static_cast<uint32_t>(now - status.lastReferenceMs) < 22000;
  const bool sourceFresh = status.lastRtcmSourceMs != 0 &&
                           static_cast<uint32_t>(now - status.lastRtcmSourceMs) < 5000;
  const bool sourceReferenceFresh = status.lastSourceReferenceMs != 0 &&
                                    static_cast<uint32_t>(now - status.lastSourceReferenceMs) < 22000;
  JsonWriter json;
  json.add("role", "base");
  json.add("name", "X20P RTK Base");
  json.add("position_mode", specifiedPositionSelected() ? "Specified antenna position" : "Survey-in");
  json.add("position_saved", positionStorageError ? "Storage error - save settings again" :
                            (positionSettingsSaved ? "Saved in ESP32" : "Default: survey-in on each boot"));

  json.add("sd_status", opusSurvey.storageMessage());
  json.add("sd_status_tone", opusSurvey.storageReady() ? "ok" : "bad");
  if (opusSurvey.recordingBusy())
  {
    json.add("state", "OPUS recording");
    json.add("state_tone", "warn");
    json.add("detail", "Raw observations are saved on the SD card independently of Wi-Fi; LoRa corrections are paused. Open the survey page for progress.");
  }
  else if (!status.gnssConfigured || positionStorageError)
  {
    json.add("state", "GNSS offline");
    json.add("state_tone", "bad");
    json.add("detail", status.configError);
  }
  else if (status.fixedFallbackInProgress || status.fixedFallbackPending)
  {
    json.add("state", "Locking timeout position");
    json.add("state_tone", "warn");
    json.add("detail", "The five-minute limit was reached; applying the latest usable survey mean as a volatile fixed ECEF base position.");
  }
  else if (status.surveyTimeoutReached && !status.forcedFixed)
  {
    json.add("state", "Survey timeout - waiting for pose");
    json.add("state_tone", "bad");
    json.add("detail", status.fixedFallbackError.length() > 0
                           ? status.fixedFallbackError
                           : "Five minutes elapsed, but no usable averaged ECEF pose is available yet. The firmware will lock the first usable mean rather than configure invalid coordinates.");
  }
  else if (!basePositionReady() && status.surveyActive && surveyFresh)
  {
    json.add("state", "Surveying");
    json.add("state_tone", "warn");
    json.add("detail", "Keep the base antenna stationary with a clear sky view. At five minutes the latest usable mean will be fixed even if the accuracy target is not met.");
  }
  else if (!basePositionReady() && status.surveySeen && !surveyFresh)
  {
    json.add("state", "Survey status stale");
    json.add("state_tone", "bad");
    json.add("detail", "No fresh UBX-NAV-SVIN report has arrived from the X20P.");
  }
  else if (!basePositionReady())
  {
    json.add("state", "Starting survey");
    json.add("state_tone", "warn");
    json.add("detail", "Waiting for the first UBX-NAV-SVIN status report from the X20P.");
  }
  else if (!appcfg::kBaseLoRaEnabled && sourceFresh && sourceReferenceFresh &&
           status.referenceGateOpen)
  {
    json.add("state", status.forcedFixed ? "RTCM active - timeout lock" : "RTCM generation active");
    json.add("state_tone", "ok");
    json.add("detail", status.forcedFixed
                           ? "The accuracy goal was missed at five minutes. The current mean is fixed and four-constellation MSM4 corrections are being generated locally; LoRa remains disabled."
                           : "The base position is ready and GPS/GLONASS/Galileo/BeiDou MSM4 corrections are being generated locally; LoRa remains disabled.");
  }
  else if (!appcfg::kBaseLoRaEnabled)
  {
    json.add("state", status.forcedFixed ? "Fixed after survey timeout" : "Base position ready");
    json.add("state_tone", "warn");
    json.add("detail", "The base position is ready and LoRa is disabled. Waiting for fresh RTCM 1005 plus MSM4 output from the X20P.");
  }
  else if (!status.radioReady)
  {
    json.add("state", "Base ready / radio fault");
    json.add("state_tone", "bad");
    json.add("detail", "The base position is ready, but the SX1276 did not initialize. Check NSS, SCK, MISO, MOSI, RESET, DIO0, 3.3 V, and GND.");
  }
  else if (correctionsFresh && referenceFresh)
  {
    json.add("state", "Corrections live");
    json.add("state_tone", "ok");
    json.add("detail", status.forcedFixed
                           ? "The five-minute fallback position is fixed; four-constellation MSM4 corrections are being forwarded over LoRa."
                           : (specifiedPositionSelected()
                                  ? "Using the saved antenna position; GPS/GLONASS/Galileo/BeiDou MSM4 corrections are being forwarded over LoRa."
                                  : "Survey-in is valid; GPS/GLONASS/Galileo/BeiDou MSM4 corrections are being forwarded over LoRa."));
  }
  else
  {
    if ((sourceFresh && !status.referenceGateOpen) || (correctionsFresh && !referenceFresh))
    {
      json.add("state", "Waiting for base reference");
      json.add("state_tone", "warn");
      json.add("detail", "Waiting for a fresh RTCM 1005 reference-position frame before forwarding corrections. The receiver sends one every 10 seconds.");
    }
    else
    {
      json.add("state", status.lastRtcmMs == 0 ? "Base position ready" : "Correction stream stalled");
      json.add("state_tone", status.lastRtcmMs == 0 ? "warn" : "bad");
      json.add("detail", status.lastRtcmMs == 0
                             ? "The base position is ready; waiting for the first RTCM output epoch."
                             : "No complete RTCM frame was transmitted in the last five seconds.");
    }
  }
  json.add("survey", specifiedPositionSelected() ?
                         (basePositionReady() ? "Specified position active" : "Applying specified position") : status.forcedFixed
                         ? "Fixed at 5-minute timeout"
                         : (status.surveyValid
                                ? "Accuracy goal accepted"
                                : (status.surveyTimeoutReached
                                       ? "Timeout reached"
                                       : (!surveyFresh && status.surveySeen
                                              ? "Status stale"
                                              : (status.surveyActive ? "Active" : "Waiting")))));
  json.add("survey_tone", specifiedPositionSelected() ? (basePositionReady() ? "ok" : "warn") : status.forcedFixed
                              ? "warn"
                              : (status.surveyValid
                                     ? "ok"
                                     : ((status.surveyTimeoutReached || (!surveyFresh && status.surveySeen))
                                            ? "bad"
                                            : "warn")));
  json.add("survey_elapsed", specifiedPositionSelected() ? "Not required" : String(status.surveyDurationS) + " s");
  json.add("survey_required", specifiedPositionSelected() ? "Uses saved coordinate on every boot" : String(appcfg::kSurveyMinSeconds) + " s minimum / " +
                                  String(appcfg::kSurveyMaxSeconds) + " s hard limit");
  json.add("mean_accuracy", specifiedPositionSelected() ? String(savedPosition.accuracy01Mm * 0.0001, 4) + " m (entered)" :
                           (status.surveySeen ? String(status.surveyMeanAccuracyM, 3) + " m" : "—"));
  json.add("accuracy_target", specifiedPositionSelected() ? "Not a survey-in" : String(appcfg::kSurveyAccuracyLimitM, 2) + " m or better");
  json.add("observations", status.surveyObservations);
  json.add("fallback", status.forcedFixed
                           ? "Current mean locked in RAM"
                           : (status.fixedFallbackPending || status.fixedFallbackInProgress
                                  ? "Applying fixed ECEF position"
                                  : (status.surveyTimeoutReached
                                         ? "Waiting for usable ECEF mean"
                                         : "Not needed")));

  json.add("latitude", status.poseValid ? String(status.latitudeDeg, 8) + "°" : "—");
  json.add("longitude", status.poseValid ? String(status.longitudeDeg, 8) + "°" : "—");
  json.add("height", status.poseValid ? String(status.ellipsoidHeightM, 3) + " m" : "—");
  json.add("position_age", Dashboard::ageText(status.lastPositionMs, now));

  json.add("gnss", status.gnssConnected ? "Connected" : "Not detected");
  json.add("gnss_tone", status.gnssConnected ? "ok" : "bad");
  json.add("fix", fixTypeText());
  json.add("fix_tone", status.fixOk ? "ok" : "warn");
  json.add("satellites", static_cast<uint32_t>(status.satellitesUsed));
  json.add("horizontal_accuracy", status.pvtSeen ? String(status.horizontalAccuracyM, 3) + " m" : "--");
  json.add("vertical_accuracy", status.pvtSeen ? String(status.verticalAccuracyM, 3) + " m" : "--");
  json.add("pdop", status.pvtSeen ? String(status.positionDop, 2) : "--");
  json.add("antenna", status.lastRfMs == 0 ? "Waiting for MON-RF" : antennaStatusText());
  json.add("antenna_tone", status.antennaStatus == 2 ? "ok" :
                                ((status.antennaStatus == 3 || status.antennaStatus == 4) ? "bad" : "warn"));
  json.add("config", status.gnssConfigured ? "Applied in RAM" : status.configError);
  json.add("config_tone", status.gnssConfigured ? "ok" : "bad");
  json.add("gnss_recovery", status.navigationSeenSinceConfig
                                ? String("NAV verified / resets ") + status.receiverResetCount
                                : String("Awaiting NAV / retries ") + status.silentConfigRetries +
                                      " / resets " + status.receiverResetCount);
  json.add("gnss_recovery_tone", status.navigationSeenSinceConfig ? "ok" : "warn");
  json.add("gnss_uart", String(gnss.currentBaud()) + " bps · RX " +
                            String(static_cast<int>(appcfg::kGnssRxPin)) + " / TX " +
                            String(static_cast<int>(appcfg::kGnssTxPin)));
  json.add("ubx_frames", gnss.validUbxFrames());
  json.add("ubx_errors", gnss.invalidUbxFrames());

  json.add("receiver_load", status.systemSeen
                                ? String(status.cpuLoadPercent) + "% CPU / " +
                                      String(status.memoryUsagePercent) + "% memory / " +
                                      String(status.ioUsagePercent) + "% I/O"
                                : "Waiting for MON-SYS");
  json.add("receiver_runtime", receiverRuntimeText());
  json.add("receiver_events", status.systemSeen
                                  ? String(status.warningCount) + " warnings / " +
                                        String(status.errorCount) + " errors"
                                  : "--");

  json.add("signal_plan", "SP2: GPS + GLONASS + Galileo + BeiDou");
  json.add("l1_signals", signalBandText(0));
  json.add("l2_signals", signalBandText(1));
  json.add("l5_signals", signalBandText(2));
  json.add("l6_signals", signalBandText(3));
  // Informational on a base: zero navigation use does not grade RAWX recording.
  json.add("navigation_carriers", navigationCarrierText());
  json.add("signal_age", Dashboard::ageText(status.lastSignalMs, now));
  json.add("rf_l1", rfBandText(0));
  json.add("rf_l2", rfBandText(1));
  json.add("rf_l5", rfBandText(2));

  json.add("rtcm_profile", "1005/10 s + 1074/1084/1094/1124 at 1 Hz + 1230/5 s");
  json.add("rtcm_generated", status.rtcmFramesGenerated);
  json.add("rtcm_generated_bytes", status.rtcmBytesGenerated);
  json.add("rtcm_msm_counts", "1074 " + String(status.rtcm1074Generated) +
                                   " / 1084 " + String(status.rtcm1084Generated) +
                                   " / 1094 " + String(status.rtcm1094Generated) +
                                   " / 1124 " + String(status.rtcm1124Generated));
  json.add("rtcm_reference_counts", "1005 " + String(status.rtcm1005Generated) +
                                         " / 1230 " + String(status.rtcm1230Generated));
  json.add("rtcm_frames", status.rtcmFramesSent);
  json.add("rtcm_bytes", status.rtcmBytesSent);
  json.add("last_rtcm", status.lastRtcmType == 0 ? "None" : String("Type ") + status.lastRtcmType);
  json.add("source_correction_age", Dashboard::ageText(status.lastRtcmSourceMs, now));
  json.add("source_reference_age", Dashboard::ageText(status.lastSourceReferenceMs, now));
  json.add("correction_age", Dashboard::ageText(status.lastRtcmMs, now));
  json.add("rtcm_1005_age", Dashboard::ageText(status.lastRtcmSentByTypeMs[rtcmradio::kRtcm1005Index], now));
  json.add("rtcm_1074_age", Dashboard::ageText(status.lastRtcmSentByTypeMs[rtcmradio::kRtcm1074Index], now));
  json.add("rtcm_1084_age", Dashboard::ageText(status.lastRtcmSentByTypeMs[rtcmradio::kRtcm1084Index], now));
  json.add("rtcm_1094_age", Dashboard::ageText(status.lastRtcmSentByTypeMs[rtcmradio::kRtcm1094Index], now));
  json.add("rtcm_1124_age", Dashboard::ageText(status.lastRtcmSentByTypeMs[rtcmradio::kRtcm1124Index], now));
  json.add("rtcm_1230_age", Dashboard::ageText(status.lastRtcmSentByTypeMs[rtcmradio::kRtcm1230Index], now));
  json.add("rtcm_queue", String(status.rtcmQueueDepth) + " pending / " +
                             String(status.rtcmQueueHighWater) + " max");
  json.add("stale_rtcm", status.staleRtcmFramesDiscarded);
  json.add("uart_backlog", String(status.gnssUartBacklogBytes) + " B now / " +
                              String(status.gnssUartBacklogHighWater) + " B max");
  json.add("reference_age", Dashboard::ageText(status.lastReferenceMs, now));
  json.add("source_crc_errors", gnss.invalidRtcmFrames());

  json.add("radio", !appcfg::kBaseLoRaEnabled
                        ? "Disabled for survey test"
                        : (status.radioReady ? "Ready" : "Initialization failed"));
  json.add("radio_tone", !appcfg::kBaseLoRaEnabled
                             ? "warn"
                             : (status.radioReady ? "ok" : "bad"));
  json.add("channel", String(appcfg::kLoRaFrequencyMHz, 3) + " MHz");
  json.add("modem", appcfg::kLoRaModeLabel);
  json.add("tx_power", String(static_cast<int>(appcfg::kLoRaTxPowerDbm)) + " dBm");
  json.add("radio_reference", "SX1276 via RadioHead RH_RF95 (PA_BOOST)");
  json.add("radio_difference", "NSS 5 / SCK 18 / MISO 19 / MOSI 23 / RESET 26 / DIO0 27");
  json.add("radio_packets", status.radioPacketsSent);
  json.add("send_failures", status.radioSendFailures);
  json.add("tx_load", String(status.txUtilizationPercent, 1) + "% / " +
                          String(status.txPacketsPerSecond, 1) + " pkt/s");
  json.add("tx_load_tone", status.txUtilizationPercent < 80.0F
                               ? "ok"
                               : (status.txUtilizationPercent < 95.0F ? "warn" : "bad"));

  json.add("ap_ssid", dashboard.ssid());
  json.add("ap_ip", dashboard.ipAddress());
  json.add("ap_clients", static_cast<uint32_t>(dashboard.clientCount()));
  json.add("uptime", Dashboard::uptimeText(now));
  return json.finish();
}

void printStats()
{
  const uint32_t now = millis();
  if (static_cast<uint32_t>(now - lastStatsPrintMs) < appcfg::kStatsPrintMs)
    return;
  lastStatsPrintMs = now;
  Serial.printf("survey active=%u valid=%u forced=%u elapsed=%lu acc=%.3fm | RTCM generated=%lu sent=%lu queue=%u stale=%lu packets=%lu load=%.1f%% failures=%lu\n",
                status.surveyActive,
                status.surveyValid,
                status.forcedFixed,
                static_cast<unsigned long>(status.surveyDurationS),
                status.surveyMeanAccuracyM,
                static_cast<unsigned long>(status.rtcmFramesGenerated),
                static_cast<unsigned long>(status.rtcmFramesSent),
                status.rtcmQueueDepth,
                static_cast<unsigned long>(status.staleRtcmFramesDiscarded),
                static_cast<unsigned long>(status.radioPacketsSent),
                status.txUtilizationPercent,
                static_cast<unsigned long>(status.radioSendFailures));
}
} // namespace

void setup()
{
  pinMode(appcfg::kBaseActivityLedPin, OUTPUT);
  digitalWrite(appcfg::kBaseActivityLedPin, LOW);
  pulseActivityLed();

  Serial.begin(appcfg::kConsoleBaud);
  delay(200);
  Serial.println("\nESP32 + ZED-X20P + SX1276 RTK base");

  const auto loaded = positionStore.load(savedPosition);
  positionSettingsSaved = loaded == baseposition::LoadResult::Saved;
  positionStorageError = loaded == baseposition::LoadResult::Error;
  selectSavedPosition();

  dashboard.begin("Base", &baseStatusJson, &skyStatusJson);
  dashboard.setUpdateAllowed([]() { return !opusSurvey.busy(); });
  dashboard.protectCapture([]() { return opusSurvey.recordingBusy(); }, []() { gnss.service(); });
  auto &server = dashboard.server();
  server.on("/survey", HTTP_GET, [&server]() { server.send_P(200, "text/html", kSurveyHtml); });
  server.on("/survey.js", HTTP_GET, [&server]() { server.send_P(200, "text/javascript", kSurveyJs); });
  server.on("/rinex.js", HTTP_GET, [&server]() { server.send_P(200, "text/javascript", kRinexJs); });
  server.on("/sd", HTTP_GET, [&server]() { server.sendHeader("Location", "/survey#storage"); server.send(302, "text/plain", "SD controls are on the survey page."); });
  server.on("/wiring.txt", HTTP_GET, [&server]() { server.send_P(200, "text/plain; charset=utf-8", kWiringText); });
  opusSurvey.begin(server, &configureOpusLogging, &getSurveyUtc, &recoverOpusReceiver);
  beginPositionSettings();
  Serial.printf("Base access point %s: %s. Dashboard: http://%s/\n",
                dashboard.ssid().c_str(), dashboard.started() ? "ready" : "failed", dashboard.ipAddress().c_str());

  if (appcfg::kBaseLoRaEnabled)
  {
    status.radioReady = configureRadio();
    Serial.println(status.radioReady ? "SX1276 ready" : "SX1276 initialization failed");
  }
  else
  {
    status.radioReady = false;
    Serial.println("SX1276 disabled: starting GNSS survey/dashboard-only mode");
  }

  gnss.setHandlers(&handleUbx, &handleRtcm, nullptr);
  configureGnss();
  gnssSerial.onReceiveError([](hardwareSerial_error_t error) {
    if (error != UART_NO_ERROR) ++surveyUartErrors;
  });
  Serial.println(status.gnssConfigured ? "X20P base configuration applied" : status.configError);
  nextGnssAttemptMs = millis() + appcfg::kGnssRetryMs;
}

void loop()
{
  dashboard.handle();
  const int uartBacklog = gnssSerial.available();
  status.gnssUartBacklogBytes =
      static_cast<uint16_t>(uartBacklog > 0 ? uartBacklog : 0);
  status.gnssUartBacklogHighWater = max(status.gnssUartBacklogHighWater,
                                        status.gnssUartBacklogBytes);
  gnss.service();
  if (opusSurvey.active())
    opusSurvey.setReceiverErrors(gnss.invalidUbxFrames() - surveyInitialUbxErrors,
                                 surveyUartErrors - surveyInitialUartErrors);
  opusSurvey.service();
  sendNextPendingRtcm();
  updateLinkMetrics();

  const uint32_t now = millis();
  if (!opusSurvey.recordingBusy() && status.gnssConfigured && !positionStorageError && !specifiedPositionSelected() &&
      status.fixedFallbackPending && !status.fixedFallbackInProgress &&
      static_cast<int32_t>(now - status.nextFixedFallbackAttemptMs) >= 0)
    lockSurveyMeanAsFixedBase();

  serviceGnssRecovery(now);

  printStats();
  delay(1);
}
