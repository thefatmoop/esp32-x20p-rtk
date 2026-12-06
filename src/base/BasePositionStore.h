#pragma once
#include <Preferences.h>
#include "BasePositionConfig.h"

namespace baseposition
{
enum class LoadResult { Empty, Saved, Error };

class Store
{
public:
  LoadResult load(Settings &settings)
  {
    Preferences nvs;
    if (!nvs.begin("base-position", false)) return LoadResult::Error;
    const bool exists = nvs.isKey("settings");
    Settings record;
    const bool ok = exists && nvs.getBytesLength("settings") == sizeof(record) &&
                    nvs.getBytes("settings", &record, sizeof(record)) == sizeof(record) && valid(record);
    nvs.end();
    if (!exists) { settings = {}; return LoadResult::Empty; }
    if (ok) settings = record;
    return ok ? LoadResult::Saved : LoadResult::Error;
  }

  bool save(const Settings &settings)
  {
    if (!valid(settings)) return false;
    const Settings &record = settings;
    Settings verify;
    Preferences nvs;
    if (!nvs.begin("base-position", false)) return false;
    // One NVS blob keeps mode and coordinate in the same committed value.
    // Identical saves do not wear flash; the caller may still restart survey-in.
    bool ok = nvs.getBytesLength("settings") == sizeof(record) &&
              nvs.getBytes("settings", &verify, sizeof(verify)) == sizeof(verify) &&
              std::memcmp(&record, &verify, sizeof(record)) == 0;
    if (!ok) ok = nvs.putBytes("settings", &record, sizeof(record)) == sizeof(record);
    nvs.end();
    if (!ok || load(verify) != LoadResult::Saved) return false;
    return std::memcmp(&record, &verify, sizeof(record)) == 0;
  }
};
} // namespace baseposition
