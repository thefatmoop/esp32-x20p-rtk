#include "UbxGnss.h"

namespace ubx
{
GnssUart::GnssUart(HardwareSerial &serial) : _serial(serial)
{
}

void GnssUart::begin(uint32_t baud,
                     int8_t rxPin,
                     int8_t txPin,
                     size_t rxBufferBytes,
                     size_t txBufferBytes)
{
  _serial.end();
  _rxPin = rxPin;
  _txPin = txPin;
  _rxBufferBytes = rxBufferBytes;
  _txBufferBytes = txBufferBytes;
  _serial.setRxBufferSize(rxBufferBytes);
  _serial.setTxBufferSize(txBufferBytes);
  _serial.begin(baud, SERIAL_8N1, rxPin, txPin);
  _currentBaud = baud;
  resetParser();
  while (_serial.available() > 0)
    _serial.read();
}

void GnssUart::end()
{
  _serial.end();
  _currentBaud = 0;
  resetParser();
}

void GnssUart::setHandlers(UbxHandler ubxHandler, RtcmHandler rtcmHandler, void *context)
{
  _ubxHandler = ubxHandler;
  _rtcmHandler = rtcmHandler;
  _handlerContext = context;
}

bool GnssUart::changeBaud(uint32_t newBaud)
{
  if (_currentBaud == 0 || newBaud == 0)
    return false;

  uint8_t baudPayload[12] = {0x00, 0x01, 0x00, 0x00};
  for (uint8_t i = 0; i < 4; ++i)
    baudPayload[4 + i] = static_cast<uint8_t>(key::kUart1Baudrate >> (8 * i));
  for (uint8_t i = 0; i < 4; ++i)
    baudPayload[8 + i] = static_cast<uint8_t>(newBaud >> (8 * i));

  writeUbx(kClassCfg, kIdCfgValset, baudPayload, sizeof(baudPayload));
  _serial.flush();
  delay(150);
  _serial.updateBaudRate(newBaud);
  _currentBaud = newBaud;
  resetParser();
  delay(20);
  while (_serial.available() > 0)
    _serial.read();
  return true;
}

bool GnssUart::controlledReset()
{
  if (_currentBaud == 0)
    return false;

  // UBX-CFG-RST hot start with a controlled software reset. This command is
  // intentionally not acknowledged; the receiver resets after consuming it.
  const uint8_t payload[4] = {0x00, 0x00, 0x01, 0x00};
  writeUbx(kClassCfg, kIdCfgRst, payload, sizeof(payload));
  _serial.flush();
  delay(250);
  resetParser();
  return true;
}

bool GnssUart::sendValset(const ConfigItem *items, size_t count, uint32_t ackTimeoutMs)
{
  if (items == nullptr || count == 0 || _currentBaud == 0)
    return false;

  uint8_t payload[kMaxValsetPayloadBytes] = {0x00, 0x01, 0x00, 0x00};
  uint16_t position = 4;

  for (size_t itemIndex = 0; itemIndex < count; ++itemIndex)
  {
    const ConfigItem &item = items[itemIndex];
    if ((item.size != 1 && item.size != 2 && item.size != 4 && item.size != 8) ||
        position + 4 + item.size > sizeof(payload))
      return false;

    for (uint8_t i = 0; i < 4; ++i)
      payload[position++] = static_cast<uint8_t>(item.key >> (8 * i));
    for (uint8_t i = 0; i < item.size; ++i)
      payload[position++] = static_cast<uint8_t>(item.value >> (8 * i));
  }

  _ackReceived = false;
  _ackPositive = false;
  writeUbx(kClassCfg, kIdCfgValset, payload, position);
  return waitForAck(kClassCfg, kIdCfgValset, ackTimeoutMs);
}

void GnssUart::service(size_t byteBudget)
{
  size_t processed = 0;
  while (_serial.available() > 0 && (byteBudget == 0 || processed < byteBudget))
  {
    const int next = _serial.read();
    if (next >= 0)
    {
      parseByte(static_cast<uint8_t>(next));
      ++processed;
    }
  }
}

void GnssUart::resetParser()
{
  _parseMode = ParseMode::Idle;
  _ubxPosition = 0;
  _ubxExpected = 0;
  _rtcmPosition = 0;
  _rtcmExpected = 0;
}

void GnssUart::parseByte(uint8_t value)
{
  switch (_parseMode)
  {
  case ParseMode::Idle:
    if (value == 0xB5)
      _parseMode = ParseMode::UbxSync2;
    else if (value == 0xD3)
    {
      _rtcmFrame[0] = value;
      _rtcmPosition = 1;
      _parseMode = ParseMode::RtcmHeader;
    }
    break;

  case ParseMode::UbxSync2:
    if (value == 0x62)
    {
      _ubxFrame[0] = 0xB5;
      _ubxFrame[1] = 0x62;
      _ubxPosition = 2;
      _parseMode = ParseMode::UbxHeader;
    }
    else if (value == 0xB5)
    {
      _parseMode = ParseMode::UbxSync2;
    }
    else if (value == 0xD3)
    {
      _rtcmFrame[0] = value;
      _rtcmPosition = 1;
      _parseMode = ParseMode::RtcmHeader;
    }
    else
    {
      _parseMode = ParseMode::Idle;
    }
    break;

  case ParseMode::UbxHeader:
    _ubxFrame[_ubxPosition++] = value;
    if (_ubxPosition == 6)
    {
      const uint16_t payloadLength = readU2(_ubxFrame + 4);
      _ubxExpected = payloadLength + 8;
      if (payloadLength > kMaxUbxPayloadBytes)
      {
        ++_invalidUbxFrames;
        resetParser();
      }
      else
      {
        _parseMode = ParseMode::UbxRest;
      }
    }
    break;

  case ParseMode::UbxRest:
    _ubxFrame[_ubxPosition++] = value;
    if (_ubxPosition >= _ubxExpected)
      dispatchUbx();
    break;

  case ParseMode::RtcmHeader:
    _rtcmFrame[_rtcmPosition++] = value;
    if (_rtcmPosition == 3)
    {
      if ((_rtcmFrame[1] & 0xFC) != 0)
      {
        ++_invalidRtcmFrames;
        resetParser();
        break;
      }

      const uint16_t payloadLength =
          (static_cast<uint16_t>(_rtcmFrame[1] & 0x03) << 8) | _rtcmFrame[2];
      _rtcmExpected = payloadLength + 6;
      if (_rtcmExpected > rtcmradio::kMaxRtcmFrameBytes)
      {
        ++_invalidRtcmFrames;
        resetParser();
      }
      else
      {
        _parseMode = ParseMode::RtcmRest;
      }
    }
    break;

  case ParseMode::RtcmRest:
    _rtcmFrame[_rtcmPosition++] = value;
    if (_rtcmPosition >= _rtcmExpected)
      dispatchRtcm();
    break;
  }
}

void GnssUart::dispatchUbx()
{
  uint8_t ckA = 0;
  uint8_t ckB = 0;
  for (uint16_t i = 2; i < _ubxExpected - 2; ++i)
  {
    ckA += _ubxFrame[i];
    ckB += ckA;
  }

  const bool valid = ckA == _ubxFrame[_ubxExpected - 2] &&
                     ckB == _ubxFrame[_ubxExpected - 1];
  if (!valid)
  {
    ++_invalidUbxFrames;
    resetParser();
    return;
  }

  ++_validUbxFrames;
  const uint8_t messageClass = _ubxFrame[2];
  const uint8_t messageId = _ubxFrame[3];
  const uint16_t payloadLength = readU2(_ubxFrame + 4);
  const uint8_t *payload = _ubxFrame + 6;

  if (messageClass == kClassAck && payloadLength >= 2 &&
      (messageId == kIdAckAck || messageId == kIdAckNak))
  {
    _ackReceived = true;
    _ackPositive = messageId == kIdAckAck;
    _ackClass = payload[0];
    _ackId = payload[1];
  }

  _parseMode = ParseMode::Idle;
  _ubxPosition = 0;
  _ubxExpected = 0;
  if (_ubxHandler != nullptr)
    _ubxHandler(_handlerContext, messageClass, messageId, payload, payloadLength);
}

void GnssUart::dispatchRtcm()
{
  const bool valid = rtcmradio::validFrame(_rtcmFrame, _rtcmExpected);
  if (valid)
    ++_validRtcmFrames;
  else
    ++_invalidRtcmFrames;

  const uint16_t frameLength = _rtcmExpected;
  _parseMode = ParseMode::Idle;
  _rtcmPosition = 0;
  _rtcmExpected = 0;
  if (valid && _rtcmHandler != nullptr)
    _rtcmHandler(_handlerContext, _rtcmFrame, frameLength);
}

void GnssUart::writeUbx(uint8_t messageClass,
                        uint8_t messageId,
                        const uint8_t *payload,
                        uint16_t length)
{
  uint8_t ckA = 0;
  uint8_t ckB = 0;
  const auto writeChecked = [&](uint8_t value) {
    _serial.write(value);
    ckA += value;
    ckB += ckA;
  };

  _serial.write(0xB5);
  _serial.write(0x62);
  writeChecked(messageClass);
  writeChecked(messageId);
  writeChecked(static_cast<uint8_t>(length));
  writeChecked(static_cast<uint8_t>(length >> 8));
  for (uint16_t i = 0; i < length; ++i)
    writeChecked(payload[i]);
  _serial.write(ckA);
  _serial.write(ckB);
}

bool GnssUart::waitForAck(uint8_t messageClass, uint8_t messageId, uint32_t timeoutMs)
{
  const uint32_t startedMs = millis();
  while (static_cast<uint32_t>(millis() - startedMs) < timeoutMs)
  {
    service();
    if (_ackReceived && _ackClass == messageClass && _ackId == messageId)
      return _ackPositive;
    delay(1);
  }
  return false;
}
} // namespace ubx
