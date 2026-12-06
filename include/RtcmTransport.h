#pragma once

#include <Arduino.h>

namespace rtcmradio
{
constexpr uint8_t kMagic0 = 'R';
constexpr uint8_t kMagic1 = 'T';
constexpr uint8_t kVersion = 1;
constexpr uint8_t kBaseAddress = 1;
constexpr uint8_t kRoverAddress = 2;

constexpr uint16_t kMaxRtcmFrameBytes = 1029; // 1023-byte payload + 6 bytes
constexpr uint8_t kFragmentHeaderBytes = 11;
constexpr uint8_t kFragmentDataBytes = 240;
constexpr uint8_t kMaxFragments = 8;
constexpr uint8_t kMaxRadioPacketBytes = kFragmentHeaderBytes + kFragmentDataBytes;

enum TrackedRtcmIndex : uint8_t
{
  kRtcm1005Index = 0,
  kRtcm1074Index,
  kRtcm1084Index,
  kRtcm1094Index,
  kRtcm1124Index,
  kRtcm1230Index,
  kTrackedRtcmTypeCount
};

inline int8_t trackedRtcmIndex(uint16_t messageType)
{
  switch (messageType)
  {
  case 1005:
    return kRtcm1005Index;
  case 1074:
    return kRtcm1074Index;
  case 1084:
    return kRtcm1084Index;
  case 1094:
    return kRtcm1094Index;
  case 1124:
    return kRtcm1124Index;
  case 1230:
    return kRtcm1230Index;
  default:
    return -1;
  }
}

inline uint32_t crc24q(const uint8_t *data, size_t length)
{
  uint32_t crc = 0;
  for (size_t i = 0; i < length; ++i)
  {
    crc ^= static_cast<uint32_t>(data[i]) << 16;
    for (uint8_t bit = 0; bit < 8; ++bit)
    {
      crc <<= 1;
      if (crc & 0x1000000UL)
        crc ^= 0x1864CFBUL;
    }
  }
  return crc & 0xFFFFFFUL;
}

inline bool validFrame(const uint8_t *frame, uint16_t length)
{
  if (frame == nullptr || length < 6 || length > kMaxRtcmFrameBytes || frame[0] != 0xD3)
    return false;

  const uint16_t payloadLength = (static_cast<uint16_t>(frame[1] & 0x03) << 8) | frame[2];
  if (payloadLength + 6 != length)
    return false;

  const uint32_t expected = (static_cast<uint32_t>(frame[length - 3]) << 16) |
                            (static_cast<uint32_t>(frame[length - 2]) << 8) |
                            frame[length - 1];
  return crc24q(frame, length - 3) == expected;
}

inline uint16_t messageType(const uint8_t *frame, uint16_t length)
{
  if (frame == nullptr || length < 5)
    return 0;
  return (static_cast<uint16_t>(frame[3]) << 4) | (frame[4] >> 4);
}

inline uint8_t fragmentCount(uint16_t frameLength)
{
  return static_cast<uint8_t>((frameLength + kFragmentDataBytes - 1) / kFragmentDataBytes);
}

inline uint8_t encodeFragment(uint8_t *packet,
                              uint16_t frameId,
                              const uint8_t *frame,
                              uint16_t frameLength,
                              uint8_t fragmentIndex)
{
  if (packet == nullptr || frame == nullptr || frameLength == 0 ||
      frameLength > kMaxRtcmFrameBytes)
    return 0;

  const uint8_t count = fragmentCount(frameLength);
  if (count == 0 || count > kMaxFragments || fragmentIndex >= count)
    return 0;

  const uint16_t offset = static_cast<uint16_t>(fragmentIndex) * kFragmentDataBytes;
  const uint16_t remaining = frameLength - offset;
  const uint8_t payloadLength = static_cast<uint8_t>(
      remaining < kFragmentDataBytes ? remaining : kFragmentDataBytes);

  packet[0] = kMagic0;
  packet[1] = kMagic1;
  packet[2] = kVersion;
  packet[3] = static_cast<uint8_t>(frameId);
  packet[4] = static_cast<uint8_t>(frameId >> 8);
  packet[5] = static_cast<uint8_t>(frameLength);
  packet[6] = static_cast<uint8_t>(frameLength >> 8);
  packet[7] = fragmentIndex;
  packet[8] = count;
  packet[9] = kFragmentDataBytes;
  packet[10] = payloadLength;
  memcpy(packet + kFragmentHeaderBytes, frame + offset, payloadLength);
  return kFragmentHeaderBytes + payloadLength;
}

enum class ReassemblyEvent : uint8_t
{
  Rejected,
  Stored,
  Duplicate,
  Complete,
  ReplacedIncomplete
};

class Reassembler
{
public:
  ReassemblyEvent ingest(const uint8_t *packet, uint8_t packetLength, uint32_t nowMs)
  {
    if (packet == nullptr || packetLength < kFragmentHeaderBytes ||
        packet[0] != kMagic0 || packet[1] != kMagic1 || packet[2] != kVersion)
      return ReassemblyEvent::Rejected;

    const uint16_t frameId = packet[3] | (static_cast<uint16_t>(packet[4]) << 8);
    const uint16_t frameLength = packet[5] | (static_cast<uint16_t>(packet[6]) << 8);
    const uint8_t index = packet[7];
    const uint8_t count = packet[8];
    const uint8_t stride = packet[9];
    const uint8_t payloadLength = packet[10];

    if (frameLength < 6 || frameLength > kMaxRtcmFrameBytes ||
        count == 0 || count > kMaxFragments || count != fragmentCount(frameLength) ||
        index >= count || stride != kFragmentDataBytes || payloadLength == 0 ||
        packetLength != kFragmentHeaderBytes + payloadLength)
      return ReassemblyEvent::Rejected;

    const uint16_t offset = static_cast<uint16_t>(index) * stride;
    const uint16_t remaining = frameLength - offset;
    const uint8_t expectedPayload = static_cast<uint8_t>(
        remaining < stride ? remaining : stride);
    if (payloadLength != expectedPayload || offset + payloadLength > frameLength)
      return ReassemblyEvent::Rejected;

    bool replacedIncomplete = false;
    if (!_active || _frameId != frameId || _frameLength != frameLength || _fragmentCount != count)
    {
      replacedIncomplete = _active;
      reset();
      _active = true;
      _frameId = frameId;
      _frameLength = frameLength;
      _fragmentCount = count;
    }

    _lastUpdateMs = nowMs;
    const uint32_t bit = 1UL << index;
    if ((_receivedMask & bit) != 0)
      return ReassemblyEvent::Duplicate;

    memcpy(_data + offset, packet + kFragmentHeaderBytes, payloadLength);
    _receivedMask |= bit;
    _receivedBytes += payloadLength;

    const uint32_t completeMask = (1UL << _fragmentCount) - 1UL;
    if (_receivedMask == completeMask && _receivedBytes == _frameLength)
      return ReassemblyEvent::Complete;

    return replacedIncomplete ? ReassemblyEvent::ReplacedIncomplete : ReassemblyEvent::Stored;
  }

  bool timedOut(uint32_t nowMs, uint32_t timeoutMs) const
  {
    return _active && static_cast<uint32_t>(nowMs - _lastUpdateMs) > timeoutMs;
  }

  void reset()
  {
    _active = false;
    _frameId = 0;
    _frameLength = 0;
    _fragmentCount = 0;
    _receivedMask = 0;
    _receivedBytes = 0;
    _lastUpdateMs = 0;
  }

  const uint8_t *data() const { return _data; }
  uint16_t length() const { return _frameLength; }
  uint16_t frameId() const { return _frameId; }
  bool active() const { return _active; }

private:
  bool _active = false;
  uint16_t _frameId = 0;
  uint16_t _frameLength = 0;
  uint8_t _fragmentCount = 0;
  uint32_t _receivedMask = 0;
  uint16_t _receivedBytes = 0;
  uint32_t _lastUpdateMs = 0;
  uint8_t _data[kMaxRtcmFrameBytes] = {};
};
} // namespace rtcmradio
