#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cerrno>

namespace baseposition
{
enum class Mode : uint8_t { SurveyIn = 0, Fixed = 1 };

struct Settings
{
  uint32_t version = 1;
  Mode mode = Mode::SurveyIn;
  uint8_t hasPosition = 0;
  int8_t hp[3] = {}; // 0.1 mm remainder, including its sign
  uint8_t reserved[3] = {};
  int32_t cm[3] = {};
  uint32_t accuracy01Mm = 0;
};

// Fixed layout for one NVS blob. NVS supplies integrity and power-loss protection.
static_assert(sizeof(Settings) == 28, "Unexpected saved settings layout");
constexpr double kPi = 3.14159265358979323846;

inline double meters(const Settings &s, unsigned axis)
{
  return s.cm[axis] * 0.01 + s.hp[axis] * 0.0001;
}

inline bool valid(const Settings &s)
{
  if (s.version != 1 || s.hasPosition > 1 || s.reserved[0] || s.reserved[1] || s.reserved[2]) return false;
  if (s.mode != Mode::SurveyIn && s.mode != Mode::Fixed) return false;
  if (!s.hasPosition)
    return s.mode == Mode::SurveyIn && s.accuracy01Mm == 0 &&
           s.cm[0] == 0 && s.cm[1] == 0 && s.cm[2] == 0 &&
           s.hp[0] == 0 && s.hp[1] == 0 && s.hp[2] == 0;
  if (s.accuracy01Mm < 1 || s.accuracy01Mm > 10000000) return false;
  double r2 = 0;
  for (unsigned i = 0; i < 3; ++i)
  {
    if (s.hp[i] < -99 || s.hp[i] > 99) return false;
    const double value = meters(s, i);
    r2 += value * value;
  }
  return r2 > 5000000.0 * 5000000.0 && r2 < 7000000.0 * 7000000.0;
}

// strtod plus full-consumption/range checks: never turn invalid input into zero.
inline bool number(const char *text, double &value)
{
  if (!text || !*text || std::strlen(text) > 48 || std::strpbrk(text, "xX")) return false;
  errno = 0;
  char *end = nullptr;
  value = std::strtod(text, &end);
  return !errno && end != text && !*end && std::isfinite(value);
}

inline bool fromEcef(double x, double y, double z, double accuracy, Settings &out)
{
  if (!std::isfinite(accuracy) || accuracy < 0.0001 || accuracy > 1000) return false;
  Settings s;
  s.mode = Mode::Fixed;
  s.hasPosition = true;
  const double axes[] = {x, y, z};
  for (unsigned i = 0; i < 3; ++i)
  {
    if (!std::isfinite(axes[i]) || std::fabs(axes[i]) > 7000000) return false;
    const int64_t units = std::llround(axes[i] * 10000.0);
    s.cm[i] = static_cast<int32_t>(units / 100);
    s.hp[i] = static_cast<int8_t>(units % 100);
  }
  s.accuracy01Mm = static_cast<uint32_t>(std::llround(accuracy * 10000.0));
  if (!valid(s)) return false;
  out = s;
  return true;
}

inline bool fromGeodetic(double lat, double lon, double height, double accuracy, Settings &out)
{
  if (!std::isfinite(lat) || lat < -90 || lat > 90 ||
      !std::isfinite(lon) || lon < -180 || lon > 180 ||
      !std::isfinite(height) || height < -1000 || height > 100000) return false;
  const double phi = lat * kPi / 180, lambda = lon * kPi / 180;
  constexpr double e2 = 6.6943799901413165e-3;
  const double n = 6378137.0 / std::sqrt(1 - e2 * std::sin(phi) * std::sin(phi));
  return fromEcef((n + height) * std::cos(phi) * std::cos(lambda),
                  (n + height) * std::cos(phi) * std::sin(lambda),
                  (n * (1 - e2) + height) * std::sin(phi), accuracy, out);
}

} // namespace baseposition
