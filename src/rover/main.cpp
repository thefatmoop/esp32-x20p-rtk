/*
  Rover firmware flow

  Boot -> Wi-Fi dashboard -> SX1276 RX -> configure X20P rover
                                      |
  Loop <--- update dashboard/stats <---+--- UBX status from X20P
    |                                 |
    +--- LoRa fragments -> RTCM CRC/reassembly -> X20P UART

  Potential future WebUI configuration fields (not currently user-adjustable):
  - CFG-NAVHPG-DGNSSMODE: RTK_FLOAT=2, RTK_FIXED=3, RTK_CAR=5
    (current: RTK_CAR=5, conservative ambiguity resolution).
  - CFG-NAVSPG-DYNMODEL: PORT=0, STAT=2, PED=3, AUTOMOT=4, SEA=5,
    AIR1=6, AIR2=7, AIR4=8, WRIST=9; additional values may not be
    supported by every X20 product (current: PED=3, recommended for mowers).
*/

#include <Arduino.h>
#include "AppConfig.h"
#include "Dashboard.h"
#include "RtcmTransport.h"
#include "UbxGnss.h"

#include <RH_RF95.h>
#include <SPI.h>

namespace
{
HardwareSerial gnssSerial(2);
ubx::GnssUart gnss(gnssSerial);
RH_RF95 radio(appcfg::kLoRaNssPin, appcfg::kLoRaDio0Pin);
Dashboard dashboard;
rtcmradio::Reassembler reassembler;

constexpr size_t kMaxSkySatellites = 128;
constexpr size_t kDriftPointCapacity = 300; // 30 s retained on the ESP32 at 10 Hz.
constexpr uint16_t kDriftOriginSamplesRequired = 50;
constexpr uint32_t kRtkAccountingPvtStaleMs = 2000;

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
  uint16_t carrierLocked = 0;
  uint16_t carrierUsed = 0;
  uint16_t rtcmCarrierCorrected = 0;
  uint16_t correctedAndUsed = 0;
  uint32_t cnoSum = 0;
};

struct DriftPoint
{
  uint32_t sequence = 0;
  uint32_t timeMs = 0;
  float eastM = 0.0F;
  float northM = 0.0F;
  float upM = 0.0F;
  uint8_t carrierSolution = 0;
};

struct DriftState
{
  bool originSet = false;
  uint16_t originSamples = 0;
  double ecefXSum = 0.0;
  double ecefYSum = 0.0;
  double ecefZSum = 0.0;
  double originEcefX = 0.0;
  double originEcefY = 0.0;
  double originEcefZ = 0.0;
  double originLatitudeRad = 0.0;
  double originLongitudeRad = 0.0;
  double originHeightM = 0.0;
  DriftPoint points[kDriftPointCapacity] = {};
  size_t nextPoint = 0;
  size_t pointCount = 0;
  uint32_t nextSequence = 1;
  uint32_t generation = 1;
  uint32_t lastPointMs = 0;
};

enum class RtkQuality : uint8_t
{
  Waiting,
  Fixed,
  Float,
  Other
};

struct RtkAvailabilityCounters
{
  bool active = false;
  RtkQuality quality = RtkQuality::Waiting;
  uint32_t lastAccountingMs = 0;
  uint64_t fixedMs = 0;
  uint64_t floatMs = 0;
  uint64_t otherMs = 0;
  uint32_t fixToFloatEvents = 0;
  uint32_t preciseToOtherEvents = 0;
  bool correctionsOld = false;
  uint32_t correctionsOldEvents = 0;
  uint64_t correctionsOldMs = 0;
};

struct RoverStatus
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

  bool pvtSeen = false;
  bool positionValid = false;
  uint8_t fixType = 0;
  bool differential = false;
  uint8_t carrierSolution = 0;
  uint8_t satellites = 0;
  double latitudeDeg = 0.0;
  double longitudeDeg = 0.0;
  double ellipsoidHeightM = 0.0;
  double mslHeightM = 0.0;
  float horizontalAccuracyM = 0.0F;
  float verticalAccuracyM = 0.0F;
  float positionDop = 0.0F;
  float groundSpeedMps = 0.0F;
  uint8_t receiverCorrectionAgeCode = 0;
  uint32_t lastPositionMs = 0;

  SatelliteView skySatellites[kMaxSkySatellites] = {};
  uint8_t skySatelliteCount = 0;
  uint32_t lastSatelliteMs = 0;

  SignalBandStatus signalBands[4] = {};
  uint16_t signalRecords = 0;
  uint32_t lastSignalMs = 0;

  bool sequenceSeen = false;
  uint16_t lastFrameId = 0;
  uint16_t lastRtcmType = 0;
  uint32_t lastRtcmMs = 0;
  uint32_t lastRtcmInjectedByTypeMs[rtcmradio::kTrackedRtcmTypeCount] = {};
  uint32_t rtcmFramesInjected = 0;
  uint32_t rtcmBytesInjected = 0;
  uint32_t rtcmWriteFailures = 0;
  uint32_t frameGaps = 0;
  uint32_t radioPacketsReceived = 0;
  uint32_t radioPacketsRejected = 0;
  uint32_t duplicateFragments = 0;
  uint32_t reassemblyDrops = 0;
  uint32_t rtcmCrcErrors = 0;
  uint32_t rxMetricWindowStartedMs = 0;
  uint32_t rxPacketsWindow = 0;
  uint16_t rxBadWindowStart = 0;
  float rxPacketsPerSecond = 0.0F;
  float rxBadPerSecond = 0.0F;
  uint32_t lastRadioPacketMs = 0;
  int16_t lastRssiDbm = 0;
  int8_t lastSnrDb = 0;
} status;

DriftState drift;
RtkAvailabilityCounters rtkAvailability;

uint32_t nextGnssAttemptMs = 0;
uint32_t lastStatsPrintMs = 0;

void pulseActivityLed()
{
  digitalWrite(appcfg::kRoverActivityLedPin, HIGH);
  delay(appcfg::kRoverActivityLedPulseMs);
  digitalWrite(appcfg::kRoverActivityLedPin, LOW);
}

const char *navigationFixName(uint8_t fixType)
{
  switch (fixType)
  {
  case 0:
    return "No fix";
  case 1:
    return "Dead reckoning";
  case 2:
    return "2D";
  case 3:
    return "3D";
  case 4:
    return "GNSS + dead reckoning";
  case 5:
    return "Time only";
  default:
    return "Unknown";
  }
}

const char *carrierSolutionName(uint8_t carrierSolution)
{
  switch (carrierSolution)
  {
  case 1:
    return "RTK float";
  case 2:
    return "RTK fixed";
  default:
    return status.differential ? "Differential" : "None";
  }
}

int8_t signalBandIndex(uint8_t gnssId, uint8_t signalId)
{
  switch (gnssId)
  {
  case 0: // GPS: L1 C/A, L2C, L5
    if (signalId == 0)
      return 0;
    if (signalId == 3 || signalId == 4)
      return 1;
    if (signalId == 6 || signalId == 7)
      return 2;
    break;
  case 1: // SBAS L1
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
  case 5: // QZSS: L1, L2, L5
    if (signalId == 0 || signalId == 1 || signalId == 12)
      return 0;
    if (signalId == 4 || signalId == 5)
      return 1;
    if (signalId == 8 || signalId == 9)
      return 2;
    break;
  case 6: // GLONASS: L1, L2
    if (signalId == 0)
      return 0;
    if (signalId == 2)
      return 1;
    break;
  case 7: // NavIC L5
    return signalId == 0 ? 2 : -1;
  }
  return -1;
}

void geodeticToEcef(double latitudeDeg,
                    double longitudeDeg,
                    double heightM,
                    double &x,
                    double &y,
                    double &z)
{
  constexpr double kSemiMajorAxisM = 6378137.0;
  constexpr double kEccentricitySquared = 6.6943799901413165e-3;
  const double latitude = latitudeDeg * DEG_TO_RAD;
  const double longitude = longitudeDeg * DEG_TO_RAD;
  const double sinLatitude = sin(latitude);
  const double cosLatitude = cos(latitude);
  const double primeVerticalRadius =
      kSemiMajorAxisM / sqrt(1.0 - kEccentricitySquared * sinLatitude * sinLatitude);
  x = (primeVerticalRadius + heightM) * cosLatitude * cos(longitude);
  y = (primeVerticalRadius + heightM) * cosLatitude * sin(longitude);
  z = (primeVerticalRadius * (1.0 - kEccentricitySquared) + heightM) * sinLatitude;
}

void ecefToGeodetic(double x,
                    double y,
                    double z,
                    double &latitudeRad,
                    double &longitudeRad,
                    double &heightM)
{
  constexpr double kSemiMajorAxisM = 6378137.0;
  constexpr double kEccentricitySquared = 6.6943799901413165e-3;
  const double horizontal = sqrt(x * x + y * y);
  longitudeRad = atan2(y, x);
  latitudeRad = atan2(z, horizontal * (1.0 - kEccentricitySquared));
  heightM = 0.0;
  for (uint8_t iteration = 0; iteration < 8; ++iteration)
  {
    const double sinLatitude = sin(latitudeRad);
    const double radius = kSemiMajorAxisM /
                          sqrt(1.0 - kEccentricitySquared * sinLatitude * sinLatitude);
    heightM = horizontal / cos(latitudeRad) - radius;
    latitudeRad = atan2(z,
                        horizontal *
                            (1.0 - kEccentricitySquared * radius / (radius + heightM)));
  }
}

void clearDriftOrigin()
{
  drift.originSet = false;
  drift.originSamples = 0;
  drift.ecefXSum = 0.0;
  drift.ecefYSum = 0.0;
  drift.ecefZSum = 0.0;
  drift.originEcefX = 0.0;
  drift.originEcefY = 0.0;
  drift.originEcefZ = 0.0;
  drift.originLatitudeRad = 0.0;
  drift.originLongitudeRad = 0.0;
  drift.originHeightM = 0.0;
  drift.nextPoint = 0;
  drift.pointCount = 0;
  drift.nextSequence = 1;
  drift.lastPointMs = 0;
  ++drift.generation;
}

void updateDriftTrace()
{
  if (!status.positionValid)
    return;

  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  geodeticToEcef(status.latitudeDeg,
                 status.longitudeDeg,
                 status.ellipsoidHeightM,
                 x,
                 y,
                 z);
  if (!isfinite(x) || !isfinite(y) || !isfinite(z))
    return;

  if (!drift.originSet)
  {
    // Average five seconds of any valid navigation position. RTK state is
    // deliberately not a gate: the plot is also useful for demonstrating
    // standalone and float drift before an RTK-fixed solution is available.
    drift.ecefXSum += x;
    drift.ecefYSum += y;
    drift.ecefZSum += z;
    ++drift.originSamples;
    if (drift.originSamples < kDriftOriginSamplesRequired)
      return;

    drift.originEcefX = drift.ecefXSum / drift.originSamples;
    drift.originEcefY = drift.ecefYSum / drift.originSamples;
    drift.originEcefZ = drift.ecefZSum / drift.originSamples;
    ecefToGeodetic(drift.originEcefX,
                   drift.originEcefY,
                   drift.originEcefZ,
                   drift.originLatitudeRad,
                   drift.originLongitudeRad,
                   drift.originHeightM);
    drift.originSet = true;
  }

  const double deltaX = x - drift.originEcefX;
  const double deltaY = y - drift.originEcefY;
  const double deltaZ = z - drift.originEcefZ;
  const double sinLatitude = sin(drift.originLatitudeRad);
  const double cosLatitude = cos(drift.originLatitudeRad);
  const double sinLongitude = sin(drift.originLongitudeRad);
  const double cosLongitude = cos(drift.originLongitudeRad);
  const double east = -sinLongitude * deltaX + cosLongitude * deltaY;
  const double north = -sinLatitude * cosLongitude * deltaX -
                       sinLatitude * sinLongitude * deltaY +
                       cosLatitude * deltaZ;
  const double up = cosLatitude * cosLongitude * deltaX +
                    cosLatitude * sinLongitude * deltaY +
                    sinLatitude * deltaZ;
  if (!isfinite(east) || !isfinite(north) || !isfinite(up))
    return;

  DriftPoint &point = drift.points[drift.nextPoint];
  point.sequence = drift.nextSequence++;
  point.timeMs = millis();
  point.eastM = static_cast<float>(east);
  point.northM = static_cast<float>(north);
  point.upM = static_cast<float>(up);
  point.carrierSolution = status.carrierSolution;
  drift.nextPoint = (drift.nextPoint + 1) % kDriftPointCapacity;
  if (drift.pointCount < kDriftPointCapacity)
    ++drift.pointCount;
  drift.lastPointMs = point.timeMs;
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
    if (bandIndex < 0)
      continue;

    SignalBandStatus &band = status.signalBands[bandIndex];
    const uint8_t quality = block[7];
    const uint8_t correctionSource = block[8];
    const uint16_t flags = ubx::readU2(block + 10);
    const bool carrierUsed = (flags & (1U << 4)) != 0;
    const bool rtcmCarrierCorrected =
        correctionSource == 4 && (flags & (1U << 7)) != 0;

    // Quality 5..7 indicates code and carrier lock with time synchronization.
    if (quality >= 5 && quality <= 7)
    {
      ++band.carrierLocked;
      band.cnoSum += block[6];
    }
    if (carrierUsed)
      ++band.carrierUsed;
    if (rtcmCarrierCorrected)
      ++band.rtcmCarrierCorrected;
    if (carrierUsed && rtcmCarrierCorrected)
      ++band.correctedAndUsed;
  }
  status.lastSignalMs = millis();
}

void handleUbx(void *,
               uint8_t messageClass,
               uint8_t messageId,
               const uint8_t *payload,
               uint16_t payloadLength)
{
  status.gnssConnected = true;
  status.lastUbxMs = millis();
  if (messageClass == ubx::kClassNav)
  {
    status.lastNavigationUbxMs = status.lastUbxMs;
    status.navigationSeenSinceConfig = true;
    status.silentConfigRetries = 0;
  }
  if (messageClass != ubx::kClassNav)
    return;

  if (messageId == ubx::kIdNavPvt && payloadLength >= 92)
  {
    status.pvtSeen = true;
    status.fixType = payload[20];
    const uint8_t flags = payload[21];
    status.positionValid = (flags & 0x01) != 0 && status.fixType >= 2 && status.fixType <= 4;
    status.differential = (flags & 0x02) != 0;
    status.carrierSolution = (flags >> 6) & 0x03;
    status.satellites = payload[23];
    status.longitudeDeg = ubx::readI4(payload + 24) * 1e-7;
    status.latitudeDeg = ubx::readI4(payload + 28) * 1e-7;
    status.ellipsoidHeightM = ubx::readI4(payload + 32) * 0.001;
    status.mslHeightM = ubx::readI4(payload + 36) * 0.001;
    status.horizontalAccuracyM = ubx::readU4(payload + 40) * 0.001F;
    status.verticalAccuracyM = ubx::readU4(payload + 44) * 0.001F;
    status.groundSpeedMps = ubx::readI4(payload + 60) * 0.001F;
    status.positionDop = ubx::readU2(payload + 76) * 0.01F;
    const uint16_t flags3 = ubx::readU2(payload + 78);
    status.receiverCorrectionAgeCode = static_cast<uint8_t>((flags3 >> 1) & 0x0F);
    status.lastPositionMs = millis();
    updateDriftTrace();
  }
  else if (messageId == ubx::kIdNavSat && payloadLength >= 8)
  {
    const size_t availableBlocks = (payloadLength - 8) / 12;
    const size_t reportedBlocks = payload[5];
    const size_t count = min(min(availableBlocks, reportedBlocks), kMaxSkySatellites);
    status.skySatelliteCount = static_cast<uint8_t>(count);
    for (size_t index = 0; index < count; ++index)
    {
      const uint8_t *block = payload + 8 + index * 12;
      SatelliteView &satellite = status.skySatellites[index];
      satellite.gnssId = block[0];
      satellite.svId = block[1];
      satellite.cnoDbHz = block[2];
      satellite.elevationDeg = static_cast<int8_t>(block[3]);
      satellite.azimuthDeg = ubx::readI2(block + 4);
      satellite.used = (ubx::readU4(block + 8) & (1UL << 3)) != 0;
    }
    status.lastSatelliteMs = millis();
  }
  else if (messageId == ubx::kIdNavSig && payloadLength >= 8)
  {
    updateSignalStatus(payload, payloadLength);
  }
}

bool configureRadio()
{
  SPI.begin(appcfg::kLoRaSckPin,
            appcfg::kLoRaMisoPin,
            appcfg::kLoRaMosiPin,
            appcfg::kLoRaNssPin);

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

  radio.setThisAddress(rtcmradio::kRoverAddress);
  radio.setHeaderFrom(rtcmradio::kRoverAddress);
  radio.setHeaderTo(rtcmradio::kBaseAddress);
  return true;
}

bool sendSignalConfiguration()
{
  // Match the base exactly so every rover-tracked signal has corresponding
  // MSM4 observations: GPS, GLONASS, Galileo, and BeiDou on SP2.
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
  delay(650);
  return true;
}

bool sendRoverConfiguration()
{
  if (!sendSignalConfiguration())
    return false;

  const ubx::ConfigItem configuration[] = {
      ubx::u4(ubx::key::kUart1Baudrate, appcfg::kGnssRunBaud),
      ubx::logical(ubx::key::kUart1Enabled, true),
      ubx::logical(ubx::key::kUart1InUbx, true),
      ubx::logical(ubx::key::kUart1InNmea, false),
      ubx::logical(ubx::key::kUart1InRtcm3, true),
      ubx::logical(ubx::key::kUart1OutUbx, true),
      ubx::logical(ubx::key::kUart1OutNmea, false),
      ubx::logical(ubx::key::kUart1OutRtcm3, false),
      ubx::u2(ubx::key::kRateMeasurement, appcfg::kRoverMeasurementPeriodMs),
      ubx::u2(ubx::key::kRateNavigation, 1),
      ubx::u1(ubx::key::kMsgNavPvtUart1, 1),
      ubx::u1(ubx::key::kMsgNavSatUart1, appcfg::kRoverDiagnosticsRateEpochs),
      ubx::u1(ubx::key::kMsgNavSigUart1, appcfg::kRoverSignalRateEpochs),
      ubx::u1(ubx::key::kMsgRtcm1005Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1006Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1074Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1077Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1084Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1087Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1094Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1097Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1124Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1127Uart1, 0),
      ubx::u1(ubx::key::kMsgRtcm1230Uart1, 0),
      ubx::u1(ubx::key::kTmodeMode, 0),
      // u-blox recommends Pedestrian dynamics for robotic lawn mowers.
      ubx::u1(ubx::key::kDynamicModel, 3),
      // RTK_CAR favors ambiguity-fix confidence over faster RTK fixed entry.
      ubx::u1(ubx::key::kDgnssMode, 5),
      ubx::logical(ubx::key::kUsbEnabled, true),
      ubx::logical(ubx::key::kUsbOutUbx, false),
      ubx::logical(ubx::key::kUsbOutNmea, true),
      ubx::logical(ubx::key::kUsbOutRtcm3, false),
      ubx::u1(ubx::key::kMsgNmeaGgaUsb, 1),
      ubx::u1(ubx::key::kMsgNmeaRmcUsb, 1)};
  return gnss.sendValset(configuration,
                         sizeof(configuration) / sizeof(configuration[0]),
                         1200);
}

bool configureGnss()
{
  status.gnssConfigured = false;
  status.gnssConfiguredAtMs = 0;
  status.navigationSeenSinceConfig = false;
  status.configError = "Probing 115200 baud";
  gnss.begin(appcfg::kGnssRunBaud,
             appcfg::kGnssRxPin,
             appcfg::kGnssTxPin,
             appcfg::kGnssRxBufferBytes,
             appcfg::kGnssTxBufferBytes);
  if (sendRoverConfiguration())
  {
    status.gnssConnected = true;
    status.gnssConfigured = true;
    status.gnssConfiguredAtMs = millis();
    status.configError = "RAM configuration acknowledged";
    return true;
  }

  status.configError = "Trying factory 38400 baud";
  gnss.begin(appcfg::kGnssFactoryBaud,
             appcfg::kGnssRxPin,
             appcfg::kGnssTxPin,
             appcfg::kGnssRxBufferBytes,
             appcfg::kGnssTxBufferBytes);
  if (!gnss.changeBaud(appcfg::kGnssRunBaud))
  {
    status.configError = "Could not change UART baud";
    return false;
  }

  if (!sendRoverConfiguration())
  {
    status.configError = "X20P did not ACK rover configuration";
    return false;
  }

  status.gnssConnected = true;
  status.gnssConfigured = true;
  status.gnssConfiguredAtMs = millis();
  status.configError = "RAM configuration acknowledged";
  return true;
}

void serviceGnssRecovery(uint32_t now)
{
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

void injectCompletedFrame()
{
  const uint16_t frameId = reassembler.frameId();
  const uint16_t frameLength = reassembler.length();
  const uint8_t *frame = reassembler.data();

  if (!rtcmradio::validFrame(frame, frameLength))
  {
    ++status.rtcmCrcErrors;
    reassembler.reset();
    return;
  }

  if (status.sequenceSeen)
  {
    const uint16_t expected = static_cast<uint16_t>(status.lastFrameId + 1);
    const uint16_t gap = static_cast<uint16_t>(frameId - expected);
    if (gap != 0 && gap < 0x8000)
      status.frameGaps += gap;
  }
  status.sequenceSeen = true;
  status.lastFrameId = frameId;
  status.lastRtcmType = rtcmradio::messageType(frame, frameLength);

  if (!status.gnssConfigured || gnssSerial.write(frame, frameLength) != frameLength)
  {
    ++status.rtcmWriteFailures;
    reassembler.reset();
    return;
  }

  ++status.rtcmFramesInjected;
  status.rtcmBytesInjected += frameLength;
  status.lastRtcmMs = millis();
  const int8_t trackedIndex = rtcmradio::trackedRtcmIndex(status.lastRtcmType);
  if (trackedIndex >= 0)
    status.lastRtcmInjectedByTypeMs[trackedIndex] = status.lastRtcmMs;
  Serial.printf("LoRa -> RTCM %u (%u bytes) -> X20P UART\n",
                status.lastRtcmType,
                frameLength);
  reassembler.reset();
}

void receiveRadio()
{
  if (!status.radioReady)
    return;

  while (radio.available())
  {
    uint8_t packet[255];
    uint8_t packetLength = sizeof(packet);
    if (!radio.recv(packet, &packetLength))
    {
      ++status.radioPacketsRejected;
      continue;
    }

    ++status.radioPacketsReceived;
    ++status.rxPacketsWindow;
    status.lastRadioPacketMs = millis();
    status.lastRssiDbm = radio.lastRssi();
    status.lastSnrDb = static_cast<int8_t>(radio.lastSNR());

    // Re-arm continuous reception before parsing or queuing up to 1029 RTCM
    // bytes for UART transmission.
    radio.available();
    pulseActivityLed();
    const rtcmradio::ReassemblyEvent event =
        reassembler.ingest(packet, packetLength, millis());

    switch (event)
    {
    case rtcmradio::ReassemblyEvent::Rejected:
      ++status.radioPacketsRejected;
      break;
    case rtcmradio::ReassemblyEvent::Duplicate:
      ++status.duplicateFragments;
      break;
    case rtcmradio::ReassemblyEvent::ReplacedIncomplete:
      ++status.reassemblyDrops;
      break;
    case rtcmradio::ReassemblyEvent::Complete:
      injectCompletedFrame();
      break;
    case rtcmradio::ReassemblyEvent::Stored:
      break;
    }
  }

  if (reassembler.timedOut(millis(), appcfg::kReassemblyTimeoutMs))
  {
    ++status.reassemblyDrops;
    reassembler.reset();
  }
}

void updateLinkMetrics()
{
  const uint32_t now = millis();
  if (status.rxMetricWindowStartedMs == 0)
  {
    status.rxMetricWindowStartedMs = now;
    status.rxBadWindowStart = radio.rxBad();
    return;
  }

  const uint32_t elapsedMs = static_cast<uint32_t>(now - status.rxMetricWindowStartedMs);
  if (elapsedMs < 5000)
    return;

  const uint16_t currentRxBad = radio.rxBad();
  const uint16_t badDelta = static_cast<uint16_t>(currentRxBad - status.rxBadWindowStart);
  status.rxPacketsPerSecond = 1000.0F * status.rxPacketsWindow / elapsedMs;
  status.rxBadPerSecond = 1000.0F * badDelta / elapsedMs;
  status.rxMetricWindowStartedMs = now;
  status.rxPacketsWindow = 0;
  status.rxBadWindowStart = currentRxBad;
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
  for (uint8_t index = 0; index < status.skySatelliteCount; ++index)
  {
    const SatelliteView &satellite = status.skySatellites[index];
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

String signalBandText(uint8_t index)
{
  if (status.lastSignalMs == 0)
    return "Waiting for NAV-SIG";
  const SignalBandStatus &band = status.signalBands[index];
  const float averageCno = band.carrierLocked == 0
                               ? 0.0F
                               : static_cast<float>(band.cnoSum) / band.carrierLocked;
  return String(band.carrierLocked) + " locked / " +
         String(band.carrierUsed) + " nav-used / " +
         String(band.correctedAndUsed) + " RTCM-used / " +
         String(averageCno, 1) + " dB-Hz";
}

String receiverCorrectionAgeText(uint8_t ageCode)
{
  switch (ageCode)
  {
  case 0:
    return "Not available";
  case 1:
    return "0-1 s";
  case 2:
    return "1-2 s";
  case 3:
    return "2-5 s";
  case 4:
    return "5-10 s";
  case 5:
    return "10-15 s";
  case 6:
    return "15-20 s";
  case 7:
    return "20-30 s";
  case 8:
    return "30-45 s";
  case 9:
    return "45-60 s";
  case 10:
    return "60-90 s";
  case 11:
    return "90-120 s";
  default:
    return ">= 120 s";
  }
}

bool receiverCorrectionsAreFresh(uint8_t ageCode)
{
  // NAV-PVT reports correction age in ranges. Codes 1-3 are less than five seconds old.
  return ageCode >= 1 && ageCode <= 3;
}

uint32_t receiverCorrectionAgeLowerBoundMs(uint8_t ageCode)
{
  static const uint32_t lowerBoundsMs[] = {
      0, 0, 1000, 2000, 5000, 10000, 15000, 20000,
      30000, 45000, 60000, 90000, 120000};
  const size_t index = min(static_cast<size_t>(ageCode),
                           sizeof(lowerBoundsMs) / sizeof(lowerBoundsMs[0]) - 1);
  return lowerBoundsMs[index];
}

bool receiverCorrectionsOlderThan15Seconds(uint32_t now)
{
  if (status.lastPositionMs == 0)
    return false;
  if (status.receiverCorrectionAgeCode == 0)
    return true;

  const uint32_t reportedLowerBound =
      receiverCorrectionAgeLowerBoundMs(status.receiverCorrectionAgeCode);
  const uint32_t timeSinceReport = now - status.lastPositionMs;
  return reportedLowerBound >= 15000 ||
         timeSinceReport >= 15000 - reportedLowerBound;
}

RtkQuality currentRtkQuality(uint32_t now)
{
  if (status.lastPositionMs == 0 ||
      static_cast<uint32_t>(now - status.lastPositionMs) > kRtkAccountingPvtStaleMs)
    return RtkQuality::Other;
  if (status.carrierSolution == 2)
    return RtkQuality::Fixed;
  if (status.carrierSolution == 1)
    return RtkQuality::Float;
  return RtkQuality::Other;
}

void updateRtkAvailabilityCounters(uint32_t now)
{
  const RtkQuality newQuality = currentRtkQuality(now);
  if (!rtkAvailability.active)
  {
    if (newQuality != RtkQuality::Fixed)
      return;

    rtkAvailability.active = true;
    rtkAvailability.quality = RtkQuality::Fixed;
    rtkAvailability.lastAccountingMs = now;
    rtkAvailability.correctionsOld = receiverCorrectionsOlderThan15Seconds(now);
    if (rtkAvailability.correctionsOld)
      ++rtkAvailability.correctionsOldEvents;
    return;
  }

  const uint32_t elapsedMs = now - rtkAvailability.lastAccountingMs;
  switch (rtkAvailability.quality)
  {
  case RtkQuality::Fixed:
    rtkAvailability.fixedMs += elapsedMs;
    break;
  case RtkQuality::Float:
    rtkAvailability.floatMs += elapsedMs;
    break;
  case RtkQuality::Other:
    rtkAvailability.otherMs += elapsedMs;
    break;
  default:
    break;
  }
  if (rtkAvailability.correctionsOld)
    rtkAvailability.correctionsOldMs += elapsedMs;

  if (rtkAvailability.quality == RtkQuality::Fixed && newQuality == RtkQuality::Float)
    ++rtkAvailability.fixToFloatEvents;
  if ((rtkAvailability.quality == RtkQuality::Fixed ||
       rtkAvailability.quality == RtkQuality::Float) &&
      newQuality == RtkQuality::Other)
    ++rtkAvailability.preciseToOtherEvents;

  const bool correctionsOld = receiverCorrectionsOlderThan15Seconds(now);
  if (!rtkAvailability.correctionsOld && correctionsOld)
    ++rtkAvailability.correctionsOldEvents;

  rtkAvailability.quality = newQuality;
  rtkAvailability.correctionsOld = correctionsOld;
  rtkAvailability.lastAccountingMs = now;
}

String accumulatedTimeText(uint64_t accumulatedMs)
{
  const uint64_t totalSeconds = accumulatedMs / 1000ULL;
  const uint64_t days = totalSeconds / 86400ULL;
  const uint8_t hours = static_cast<uint8_t>((totalSeconds / 3600ULL) % 24ULL);
  const uint8_t minutes = static_cast<uint8_t>((totalSeconds / 60ULL) % 60ULL);
  const uint8_t seconds = static_cast<uint8_t>(totalSeconds % 60ULL);
  char text[36];
  if (days > 0)
    snprintf(text, sizeof(text), "%llu d %02u:%02u:%02u",
             static_cast<unsigned long long>(days), hours, minutes, seconds);
  else
    snprintf(text, sizeof(text), "%02u:%02u:%02u", hours, minutes, seconds);
  return String(text);
}

const char *rtkAccountingStateText()
{
  if (!rtkAvailability.active)
    return "Waiting for first RTK fix";
  switch (rtkAvailability.quality)
  {
  case RtkQuality::Fixed:
    return "RTK fixed";
  case RtkQuality::Float:
    return "RTK float";
  default:
    return "Below float / solution stale";
  }
}

const DriftPoint *latestDriftPoint()
{
  if (drift.pointCount == 0)
    return nullptr;
  const size_t index = (drift.nextPoint + kDriftPointCapacity - 1) % kDriftPointCapacity;
  return &drift.points[index];
}

String driftOriginText()
{
  if (drift.originSet)
    return String("Locked from ") + kDriftOriginSamplesRequired + " valid position samples";
  return String("Acquiring valid position ") + drift.originSamples + " / " +
         kDriftOriginSamplesRequired;
}

String trackStatusJson(uint32_t sinceSequence)
{
  // If the browser cursor is newer than this generation (for example after
  // another client resets the origin), return the retained trace from its start.
  uint32_t effectiveSince = sinceSequence;
  if (effectiveSince >= drift.nextSequence && effectiveSince != 0)
    effectiveSince = 0;

  String json;
  json.reserve(512 + drift.pointCount * 72);
  json = F("{\"origin_ready\":");
  json += drift.originSet ? F("true") : F("false");
  json += F(",\"origin_samples\":");
  json += String(drift.originSamples);
  json += F(",\"origin_required\":");
  json += String(kDriftOriginSamplesRequired);
  json += F(",\"generation\":");
  json += String(drift.generation);
  json += F(",\"latest_seq\":");
  json += String(drift.nextSequence - 1);
  json += F(",\"age_ms\":");
  if (drift.lastPointMs == 0)
    json += F("null");
  else
    json += String(static_cast<uint32_t>(millis() - drift.lastPointMs));
  json += F(",\"origin_lat\":");
  if (drift.originSet)
    json += String(drift.originLatitudeRad * RAD_TO_DEG, 9);
  else
    json += F("null");
  json += F(",\"origin_lon\":");
  if (drift.originSet)
    json += String(drift.originLongitudeRad * RAD_TO_DEG, 9);
  else
    json += F("null");
  json += F(",\"origin_height\":");
  if (drift.originSet)
    json += String(drift.originHeightM, 3);
  else
    json += F("null");
  json += F(",\"points\":[");

  bool first = true;
  const size_t oldest =
      (drift.nextPoint + kDriftPointCapacity - drift.pointCount) % kDriftPointCapacity;
  for (size_t offset = 0; offset < drift.pointCount; ++offset)
  {
    const DriftPoint &point = drift.points[(oldest + offset) % kDriftPointCapacity];
    if (point.sequence <= effectiveSince)
      continue;
    if (!first)
      json += ',';
    first = false;
    json += '[';
    json += String(point.sequence);
    json += ',';
    json += String(point.timeMs);
    json += ',';
    json += String(point.eastM, 4);
    json += ',';
    json += String(point.northM, 4);
    json += ',';
    json += String(point.upM, 4);
    json += ',';
    json += String(point.carrierSolution);
    json += ']';
  }
  json += F("]}");
  return json;
}

String roverStatusJson()
{
  const uint32_t now = millis();
  const bool pvtFresh = status.lastPositionMs != 0 &&
                        static_cast<uint32_t>(now - status.lastPositionMs) < 4000;
  const bool transportFresh = status.lastRtcmMs != 0 &&
                              static_cast<uint32_t>(now - status.lastRtcmMs) < 5000;
  const bool receiverCorrectionAvailable = status.receiverCorrectionAgeCode != 0;
  const bool receiverCorrectionsFresh = pvtFresh && status.differential &&
                                        receiverCorrectionsAreFresh(status.receiverCorrectionAgeCode);
  const DriftPoint *latestDrift = latestDriftPoint();
  JsonWriter json;
  json.add("role", "rover");
  json.add("name", "X20P RTK Rover");

  if (!status.radioReady)
  {
    json.add("state", "Radio fault");
    json.add("state_tone", "bad");
    json.add("detail", "The SX1276 did not initialize. Check NSS, SCK, MISO, MOSI, RESET, DIO0, 3.3 V, and GND.");
  }
  else if (!status.gnssConfigured)
  {
    json.add("state", "GNSS offline");
    json.add("state_tone", "bad");
    json.add("detail", status.configError);
  }
  else if (status.carrierSolution == 2 && receiverCorrectionsFresh)
  {
    json.add("state", "RTK fixed");
    json.add("state_tone", "ok");
    json.add("detail", "The rover has a fixed carrier-phase solution. NMEA GGA and RMC are live on the X20P USB port.");
  }
  else if (!pvtFresh && status.pvtSeen)
  {
    json.add("state", "Solution stale");
    json.add("state_tone", "bad");
    json.add("detail", "No fresh UBX-NAV-PVT solution has arrived from the X20P.");
  }
  else if (receiverCorrectionAvailable && !receiverCorrectionsFresh)
  {
    json.add("state", "Receiver corrections stale");
    json.add("state_tone", "bad");
    json.add("detail", "The X20P reports stale differential corrections, even if RTCM transport is still active.");
  }
  else if (status.carrierSolution == 1 && receiverCorrectionsFresh)
  {
    json.add("state", "RTK float");
    json.add("state_tone", "warn");
    json.add("detail", "Corrections are arriving; waiting for the ambiguities to fix.");
  }
  else if (transportFresh)
  {
    json.add("state", "Corrections not applied");
    json.add("state_tone", "bad");
    json.add("detail", "RTCM is reaching the ESP32, but the X20P reports no current differential correction age.");
  }
  else if (status.lastRtcmMs != 0)
  {
    json.add("state", "RTCM transport stale");
    json.add("state_tone", "bad");
    json.add("detail", "No complete RTCM frame has reached the X20P UART in the last five seconds.");
  }
  else
  {
    json.add("state", "Waiting for RTK");
    json.add("state_tone", "warn");
    json.add("detail", "No complete RTCM frame has arrived yet.");
  }

  json.add("fix", pvtFresh ? carrierSolutionName(status.carrierSolution) : "No live solution");
  json.add("fix_tone", receiverCorrectionsFresh && status.carrierSolution == 2
                           ? "ok"
                           : (receiverCorrectionsFresh && status.carrierSolution == 1 ? "warn" : "bad"));
  json.add("nav_fix", pvtFresh ? navigationFixName(status.fixType) : "Stale");
  json.add("differential", status.differential ? "Applied" : "Not yet");
  json.add("differential_tone", status.differential ? "ok" : "warn");
  json.add("satellites", static_cast<uint32_t>(status.satellites));
  json.add("horizontal_accuracy", pvtFresh ? String(status.horizontalAccuracyM, 3) + " m" : "—");
  json.add("vertical_accuracy", pvtFresh ? String(status.verticalAccuracyM, 3) + " m" : "—");
  json.add("pdop", pvtFresh ? String(status.positionDop, 2) : "—");
  json.add("correction_age", pvtFresh
                                 ? receiverCorrectionAgeText(status.receiverCorrectionAgeCode)
                                 : "Stale NAV-PVT");
  json.add("correction_age_tone", receiverCorrectionsFresh ? "ok" : "bad");

  json.add("availability_state", rtkAccountingStateText());
  json.add("availability_state_tone", !rtkAvailability.active
                                          ? "warn"
                                          : (rtkAvailability.quality == RtkQuality::Fixed
                                                 ? "ok"
                                                 : (rtkAvailability.quality == RtkQuality::Float ? "warn" : "bad")));
  json.add("rtk_fixed_time", accumulatedTimeText(rtkAvailability.fixedMs));
  json.add("fix_to_float_events", rtkAvailability.fixToFloatEvents);
  json.add("fix_to_float_events_tone", rtkAvailability.fixToFloatEvents == 0 ? "ok" : "warn");
  json.add("rtk_float_time", accumulatedTimeText(rtkAvailability.floatMs));
  json.add("below_float_events", rtkAvailability.preciseToOtherEvents);
  json.add("below_float_events_tone", rtkAvailability.preciseToOtherEvents == 0 ? "ok" : "bad");
  json.add("below_float_time", accumulatedTimeText(rtkAvailability.otherMs));
  json.add("old_correction_events", rtkAvailability.correctionsOldEvents);
  json.add("old_correction_events_tone", rtkAvailability.correctionsOldEvents == 0 ? "ok" : "bad");
  json.add("old_correction_time", accumulatedTimeText(rtkAvailability.correctionsOldMs));
  json.add("transport_age", Dashboard::ageText(status.lastRtcmMs, now));
  json.add("transport_age_tone", transportFresh ? "ok" : "bad");
  json.add("rtcm_1005_age", Dashboard::ageText(status.lastRtcmInjectedByTypeMs[rtcmradio::kRtcm1005Index], now));
  json.add("rtcm_1074_age", Dashboard::ageText(status.lastRtcmInjectedByTypeMs[rtcmradio::kRtcm1074Index], now));
  json.add("rtcm_1084_age", Dashboard::ageText(status.lastRtcmInjectedByTypeMs[rtcmradio::kRtcm1084Index], now));
  json.add("rtcm_1094_age", Dashboard::ageText(status.lastRtcmInjectedByTypeMs[rtcmradio::kRtcm1094Index], now));
  json.add("rtcm_1124_age", Dashboard::ageText(status.lastRtcmInjectedByTypeMs[rtcmradio::kRtcm1124Index], now));
  json.add("rtcm_1230_age", Dashboard::ageText(status.lastRtcmInjectedByTypeMs[rtcmradio::kRtcm1230Index], now));

  json.add("latitude", status.positionValid && pvtFresh ? String(status.latitudeDeg, 8) + "°" : "—");
  json.add("longitude", status.positionValid && pvtFresh ? String(status.longitudeDeg, 8) + "°" : "—");
  json.add("height", status.positionValid && pvtFresh ? String(status.mslHeightM, 3) + " m" : "—");
  json.add("ground_speed", pvtFresh ? String(status.groundSpeedMps, 2) + " m/s" : "—");
  json.add("position_age", Dashboard::ageText(status.lastPositionMs, now));

  json.add("drift_origin", driftOriginText());
  json.add("drift_origin_tone", drift.originSet ? "ok" : "warn");
  json.add("local_east", latestDrift == nullptr ? "--" : String(latestDrift->eastM, 3) + " m");
  json.add("local_north", latestDrift == nullptr ? "--" : String(latestDrift->northM, 3) + " m");
  json.add("local_up", latestDrift == nullptr ? "--" : String(latestDrift->upM, 3) + " m");
  json.add("local_radius", latestDrift == nullptr
                               ? "--"
                               : String(sqrtf(latestDrift->eastM * latestDrift->eastM +
                                              latestDrift->northM * latestDrift->northM),
                                        3) +
                                     " m");
  json.add("drift_samples", static_cast<uint32_t>(drift.pointCount));
  json.add("drift_age", Dashboard::ageText(drift.lastPointMs, now));

  json.add("gnss", status.gnssConnected ? "Connected" : "Not detected");
  json.add("gnss_tone", status.gnssConnected ? "ok" : "bad");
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
  json.add("pi_output", status.gnssConfigured ? "X20P USB - GGA/RMC at 10 Hz" : "Not configured");
  json.add("pi_output_tone", status.gnssConfigured ? "ok" : "bad");
  json.add("satellite_age", Dashboard::ageText(status.lastSatelliteMs, now));
  json.add("ubx_errors", gnss.invalidUbxFrames());

  json.add("signal_plan", "SP2: GPS + GLONASS + Galileo + BeiDou");
  json.add("l1_signals", signalBandText(0));
  json.add("l2_signals", signalBandText(1));
  json.add("l5_signals", signalBandText(2));
  json.add("l6_signals", signalBandText(3));
  static const char *const toneKeys[] = {
      "l1_signals_tone", "l2_signals_tone", "l5_signals_tone", "l6_signals_tone"};
  for (uint8_t index = 0; index < 4; ++index)
  {
    const char *tone = status.lastSignalMs == 0
                           ? "warn"
                           : (status.signalBands[index].correctedAndUsed > 0
                                  ? "ok"
                                  : (status.signalBands[index].carrierUsed > 0 ? "warn" : "bad"));
    json.add(toneKeys[index], tone);
  }
  const bool allPrimaryBandsCorrected = status.lastSignalMs != 0 &&
                                        status.signalBands[0].correctedAndUsed > 0 &&
                                        status.signalBands[1].correctedAndUsed > 0 &&
                                        status.signalBands[2].correctedAndUsed > 0;
  json.add("all_bands", status.lastSignalMs == 0
                            ? "Waiting for NAV-SIG"
                            : (allPrimaryBandsCorrected
                                   ? "L1 / L2 / L5 corrected carriers are nav-used"
                                   : "One or more primary bands lack corrected nav-used carrier"));
  json.add("all_bands_tone", allPrimaryBandsCorrected ? "ok" : "warn");
  json.add("signal_age", Dashboard::ageText(status.lastSignalMs, now));

  json.add("rtcm_profile", "1005/10 s + 1074/1084/1094/1124 at 1 Hz + 1230/5 s");
  json.add("rtcm_frames", status.rtcmFramesInjected);
  json.add("rtcm_bytes", status.rtcmBytesInjected);
  json.add("last_rtcm", status.lastRtcmType == 0 ? "None" : String("Type ") + status.lastRtcmType);
  json.add("frame_gaps", status.frameGaps);
  json.add("write_failures", status.rtcmWriteFailures);
  json.add("correction_errors", String(status.rtcmCrcErrors) + " CRC · " + status.radioPacketsRejected + " rejected");

  json.add("radio", status.radioReady ? "Listening" : "Initialization failed");
  json.add("radio_tone", status.radioReady ? "ok" : "bad");
  json.add("channel", String(appcfg::kLoRaFrequencyMHz, 3) + " MHz");
  json.add("modem", appcfg::kLoRaModeLabel);
  json.add("radio_reference", "SX1276 via RadioHead RH_RF95 (PA_BOOST)");
  json.add("radio_difference", "NSS 5 / SCK 18 / MISO 19 / MOSI 23 / RESET 26 / DIO0 27");
  json.add("radio_packet_age", Dashboard::ageText(status.lastRadioPacketMs, now));
  json.add("rssi", status.radioPacketsReceived == 0 ? "—" : String(status.lastRssiDbm) + " dBm");
  json.add("snr", status.radioPacketsReceived == 0
                      ? "—"
                      : String(static_cast<int>(status.lastSnrDb)) + " dB");
  json.add("radio_packets", status.radioPacketsReceived);
  json.add("rx_rate", String(status.rxPacketsPerSecond, 1) + " good / " +
                          String(status.rxBadPerSecond, 1) + " bad pkt/s");
  json.add("rx_rate_tone", status.rxBadPerSecond == 0.0F
                               ? "ok"
                               : (status.rxBadPerSecond < 1.0F ? "warn" : "bad"));
  json.add("phy_rx_errors", static_cast<uint32_t>(radio.rxBad()));
  json.add("duplicate_fragments", status.duplicateFragments);
  json.add("reassembly_drops", status.reassemblyDrops);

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
  Serial.printf("fix=%s sats=%u x20CorrAge=%s transportAge=%s | packets=%lu RTCM=%lu drops=%lu RSSI=%d SNR=%d\n",
                carrierSolutionName(status.carrierSolution),
                status.satellites,
                receiverCorrectionAgeText(status.receiverCorrectionAgeCode).c_str(),
                Dashboard::ageText(status.lastRtcmMs, now).c_str(),
                static_cast<unsigned long>(status.radioPacketsReceived),
                static_cast<unsigned long>(status.rtcmFramesInjected),
                static_cast<unsigned long>(status.reassemblyDrops),
                status.lastRssiDbm,
                status.lastSnrDb);
}
} // namespace

void setup()
{
  pinMode(appcfg::kRoverActivityLedPin, OUTPUT);
  digitalWrite(appcfg::kRoverActivityLedPin, LOW);
  pulseActivityLed();

  Serial.begin(appcfg::kConsoleBaud);
  delay(200);
  Serial.println("\nESP32 + ZED-X20P + SX1276 RTK rover");

  dashboard.begin("Rover",
                  &roverStatusJson,
                  &skyStatusJson,
                  &trackStatusJson,
                  &clearDriftOrigin);
  Serial.printf("Dashboard: connect to %s, browse to http://%s/\n",
                dashboard.ssid().c_str(),
                dashboard.ipAddress().c_str());

  status.radioReady = configureRadio();
  Serial.println(status.radioReady ? "SX1276 ready" : "SX1276 initialization failed");

  gnss.setHandlers(&handleUbx, nullptr, nullptr);
  configureGnss();
  Serial.println(status.gnssConfigured ? "X20P rover configuration applied" : status.configError);
  nextGnssAttemptMs = millis() + appcfg::kGnssRetryMs;
}

void loop()
{
  receiveRadio();
  gnss.service();
  dashboard.handle();
  updateLinkMetrics();

  const uint32_t now = millis();
  serviceGnssRecovery(now);
  updateRtkAvailabilityCounters(now);

  printStats();
  delay(1);
}
