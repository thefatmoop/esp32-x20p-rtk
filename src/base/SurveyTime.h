#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>

// GNSS UTC, not the browser clock. Position fix quality is deliberately separate.
class SurveyTime
{
public:
  void update(const uint8_t *pvt, size_t length, uint32_t now)
  {
    _valid = false;
    if (length < 92 || (pvt[11] & 7) != 7) return;
    const unsigned year = pvt[4] | (unsigned(pvt[5]) << 8);
    const unsigned month = pvt[6], day = pvt[7];
    static const unsigned days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (year < 2020 || year > 2099 || month < 1 || month > 12) return;
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (day < 1 || day > days[month - 1] + (month == 2 && leap) ||
        pvt[8] > 23 || pvt[9] > 59 || pvt[10] > 60) return;
    const uint32_t accuracyNs = uint32_t(pvt[12]) | (uint32_t(pvt[13]) << 8) |
                                (uint32_t(pvt[14]) << 16) | (uint32_t(pvt[15]) << 24);
    if (accuracyNs > 1000000000u) return;
    snprintf(_utc, sizeof(_utc), "%04u%02u%02u_%02u%02u%02u", year, month, day,
             unsigned(pvt[8]), unsigned(pvt[9]), unsigned(pvt[10]));
    _updated = now;
    _valid = true;
  }
  bool get(char *out, size_t length, uint32_t now) const
  {
    if (!_valid || uint32_t(now - _updated) > 5000 || length < sizeof(_utc)) return false;
    snprintf(out, length, "%s", _utc);
    return true;
  }
private:
  char _utc[16]{};
  uint32_t _updated = 0;
  bool _valid = false;
};
