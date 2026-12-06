#pragma once

#include <Arduino.h>
#include <HardwareSerial.h>

#include "RtcmTransport.h"

namespace ubx
{
constexpr uint8_t kClassCfg = 0x06;
constexpr uint8_t kIdCfgRst = 0x04;
constexpr uint8_t kIdCfgValset = 0x8A;
constexpr uint8_t kClassAck = 0x05;
constexpr uint8_t kIdAckNak = 0x00;
constexpr uint8_t kIdAckAck = 0x01;
constexpr uint8_t kClassNav = 0x01;
constexpr uint8_t kIdNavPvt = 0x07;
constexpr uint8_t kIdNavSat = 0x35;
constexpr uint8_t kIdNavSvin = 0x3B;
constexpr uint8_t kIdNavSig = 0x43;
constexpr uint8_t kClassMon = 0x0A;
constexpr uint8_t kIdMonRf = 0x38;
constexpr uint8_t kIdMonSys = 0x39;

// Raw configuration key IDs from the u-blox X20 HPG interface description.
// Values are written little-endian with UBX-CFG-VALSET to the RAM layer.
namespace key
{
constexpr uint32_t kUart1Baudrate = 0x40520001;
constexpr uint32_t kUart1Enabled = 0x10520005;
constexpr uint32_t kUart1InUbx = 0x10730001;
constexpr uint32_t kUart1InNmea = 0x10730002;
constexpr uint32_t kUart1InRtcm3 = 0x10730004;
constexpr uint32_t kUart1OutUbx = 0x10740001;
constexpr uint32_t kUart1OutNmea = 0x10740002;
constexpr uint32_t kUart1OutRtcm3 = 0x10740004;

constexpr uint32_t kUsbEnabled = 0x10650001;
constexpr uint32_t kUsbOutUbx = 0x10780001;
constexpr uint32_t kUsbOutNmea = 0x10780002;
constexpr uint32_t kUsbOutRtcm3 = 0x10780004;

constexpr uint32_t kMsgNavPvtUart1 = 0x20910007;
constexpr uint32_t kMsgNavSatUart1 = 0x20910016;
constexpr uint32_t kMsgNavSvinUart1 = 0x20910089;
constexpr uint32_t kMsgNavSigUart1 = 0x20910346;
constexpr uint32_t kMsgMonRfUart1 = 0x2091035A;
constexpr uint32_t kMsgMonSysUart1 = 0x2091069E;
constexpr uint32_t kMsgNmeaGgaUsb = 0x209100BD;
constexpr uint32_t kMsgNmeaRmcUsb = 0x209100AE;

constexpr uint32_t kMsgRtcm1005Uart1 = 0x209102BE;
constexpr uint32_t kMsgRtcm1006Uart1 = 0x209102C3;
constexpr uint32_t kMsgRtcm1074Uart1 = 0x2091035F;
constexpr uint32_t kMsgRtcm1077Uart1 = 0x209102CD;
constexpr uint32_t kMsgRtcm1084Uart1 = 0x20910364; // X20P-01B / HPG 2.10 only
constexpr uint32_t kMsgRtcm1087Uart1 = 0x209102D2;
constexpr uint32_t kMsgRtcm1094Uart1 = 0x20910369;
constexpr uint32_t kMsgRtcm1097Uart1 = 0x20910319;
constexpr uint32_t kMsgRtcm1124Uart1 = 0x2091036E;
constexpr uint32_t kMsgRtcm1127Uart1 = 0x209102D7;
constexpr uint32_t kMsgRtcm1230Uart1 = 0x20910304; // X20P-01B / HPG 2.10 only

constexpr uint32_t kRateMeasurement = 0x30210001;
constexpr uint32_t kRateNavigation = 0x30210002;
constexpr uint32_t kTmodeMode = 0x20030001;
constexpr uint32_t kTmodePosType = 0x20030002;
constexpr uint32_t kTmodeEcefX = 0x40030003;
constexpr uint32_t kTmodeEcefY = 0x40030004;
constexpr uint32_t kTmodeEcefZ = 0x40030005;
constexpr uint32_t kTmodeEcefXHp = 0x20030006;
constexpr uint32_t kTmodeEcefYHp = 0x20030007;
constexpr uint32_t kTmodeEcefZHp = 0x20030008;
constexpr uint32_t kTmodeFixedPosAcc = 0x4003000F;
constexpr uint32_t kTmodeSvinMinDur = 0x40030010;
constexpr uint32_t kTmodeSvinAccLimit = 0x40030011;
constexpr uint32_t kDynamicModel = 0x20110021;
constexpr uint32_t kDgnssMode = 0x20140011;

// Matching full SP2 signal plan shared by base and rover.
constexpr uint32_t kSignalPlan = 0x2031003A;
constexpr uint32_t kSignalGpsEnabled = 0x1031001F;
constexpr uint32_t kSignalGpsL1CaEnabled = 0x10310001;
constexpr uint32_t kSignalGpsL2CEnabled = 0x10310003;
constexpr uint32_t kSignalGpsL5Enabled = 0x10310004;
constexpr uint32_t kSignalSbasEnabled = 0x10310020;
constexpr uint32_t kSignalGalEnabled = 0x10310021;
constexpr uint32_t kSignalGalE1Enabled = 0x10310007;
constexpr uint32_t kSignalGalE5AEnabled = 0x10310009;
constexpr uint32_t kSignalGalE5BEnabled = 0x1031000A;
constexpr uint32_t kSignalGalE6Enabled = 0x1031000B;
constexpr uint32_t kSignalBdsEnabled = 0x10310022;
constexpr uint32_t kSignalBdsB1IEnabled = 0x1031000D;
constexpr uint32_t kSignalBdsB1CEnabled = 0x1031000F;
constexpr uint32_t kSignalBdsB2IEnabled = 0x1031000E;
constexpr uint32_t kSignalBdsB2AEnabled = 0x10310028;
constexpr uint32_t kSignalBdsB3IEnabled = 0x10310010;
constexpr uint32_t kSignalQzssEnabled = 0x10310024;
constexpr uint32_t kSignalGloEnabled = 0x10310025;
constexpr uint32_t kSignalGloL1Enabled = 0x10310018;
constexpr uint32_t kSignalGloL2Enabled = 0x1031001A;
constexpr uint32_t kSignalNavicEnabled = 0x10310026;
} // namespace key

struct ConfigItem
{
  uint32_t key;
  uint64_t value;
  uint8_t size;
};

inline ConfigItem logical(uint32_t key, bool value)
{
  return {key, value ? 1U : 0U, 1};
}

inline ConfigItem u1(uint32_t key, uint8_t value)
{
  return {key, value, 1};
}

inline ConfigItem u2(uint32_t key, uint16_t value)
{
  return {key, value, 2};
}

inline ConfigItem u4(uint32_t key, uint32_t value)
{
  return {key, value, 4};
}

inline ConfigItem i1(uint32_t key, int8_t value)
{
  return {key, static_cast<uint8_t>(value), 1};
}

inline ConfigItem i4(uint32_t key, int32_t value)
{
  return {key, static_cast<uint32_t>(value), 4};
}

class GnssUart
{
public:
  using UbxHandler = void (*)(void *context,
                              uint8_t messageClass,
                              uint8_t messageId,
                              const uint8_t *payload,
                              uint16_t payloadLength);
  using RtcmHandler = void (*)(void *context, const uint8_t *frame, uint16_t frameLength);

  explicit GnssUart(HardwareSerial &serial);

  void begin(uint32_t baud,
             int8_t rxPin,
             int8_t txPin,
             size_t rxBufferBytes,
             size_t txBufferBytes);
  void end();
  void setHandlers(UbxHandler ubxHandler, RtcmHandler rtcmHandler, void *context);

  // Change a receiver at its current baud to newBaud. The baud key becomes
  // active immediately, so no ACK is expected; the host changes after TX drains.
  bool changeBaud(uint32_t newBaud);
  bool controlledReset();

  bool sendValset(const ConfigItem *items, size_t count, uint32_t ackTimeoutMs = 1000);
  void service(size_t byteBudget = 0);

  uint32_t validUbxFrames() const { return _validUbxFrames; }
  uint32_t invalidUbxFrames() const { return _invalidUbxFrames; }
  uint32_t validRtcmFrames() const { return _validRtcmFrames; }
  uint32_t invalidRtcmFrames() const { return _invalidRtcmFrames; }
  uint32_t currentBaud() const { return _currentBaud; }

private:
  enum class ParseMode : uint8_t
  {
    Idle,
    UbxSync2,
    UbxHeader,
    UbxRest,
    RtcmHeader,
    RtcmRest
  };

  // NAV-SIG can contain up to 255 16-byte signal blocks (4088 bytes).
#if defined(RTK_BASE_FIRMWARE)
  // RAWX: 16-byte header plus up to 255 32-byte measurements.
  static constexpr uint16_t kMaxUbxPayloadBytes = 8176;
#else
  static constexpr uint16_t kMaxUbxPayloadBytes = 4096;
#endif
  static constexpr uint16_t kMaxUbxFrameBytes = kMaxUbxPayloadBytes + 8;
  static constexpr uint16_t kMaxValsetPayloadBytes = 240;

  void resetParser();
  void parseByte(uint8_t value);
  void dispatchUbx();
  void dispatchRtcm();
  void writeUbx(uint8_t messageClass, uint8_t messageId, const uint8_t *payload, uint16_t length);
  bool waitForAck(uint8_t messageClass, uint8_t messageId, uint32_t timeoutMs);

  HardwareSerial &_serial;
  int8_t _rxPin = -1;
  int8_t _txPin = -1;
  size_t _rxBufferBytes = 0;
  size_t _txBufferBytes = 0;
  uint32_t _currentBaud = 0;

  ParseMode _parseMode = ParseMode::Idle;
  uint8_t _ubxFrame[kMaxUbxFrameBytes] = {};
  uint16_t _ubxPosition = 0;
  uint16_t _ubxExpected = 0;
  uint8_t _rtcmFrame[rtcmradio::kMaxRtcmFrameBytes] = {};
  uint16_t _rtcmPosition = 0;
  uint16_t _rtcmExpected = 0;

  UbxHandler _ubxHandler = nullptr;
  RtcmHandler _rtcmHandler = nullptr;
  void *_handlerContext = nullptr;

  bool _ackReceived = false;
  bool _ackPositive = false;
  uint8_t _ackClass = 0;
  uint8_t _ackId = 0;

  uint32_t _validUbxFrames = 0;
  uint32_t _invalidUbxFrames = 0;
  uint32_t _validRtcmFrames = 0;
  uint32_t _invalidRtcmFrames = 0;
};

inline uint16_t readU2(const uint8_t *data)
{
  return data[0] | (static_cast<uint16_t>(data[1]) << 8);
}

inline uint32_t readU4(const uint8_t *data)
{
  return data[0] | (static_cast<uint32_t>(data[1]) << 8) |
         (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

inline int16_t readI2(const uint8_t *data)
{
  return static_cast<int16_t>(readU2(data));
}

inline int32_t readI4(const uint8_t *data)
{
  return static_cast<int32_t>(readU4(data));
}
} // namespace ubx
