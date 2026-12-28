#pragma once

#include "core_types.h"

namespace doorcore {

enum SettingId : uint8_t {
  UNLATCH_SECONDS,
  REMOTE_UNLATCH,
  LOCKOUT_ENABLED,
  LOCKOUT_FAILURES,
  LOCKOUT_SECONDS,
  LOCKOUT_MAX_SECONDS,
  GUEST_LIMIT_ENABLED,
  GUEST_LIMIT_FAILURES,
  GUEST_LIMIT_HOURS,
  GUEST_LENGTH,
  RESIDENT_MIN_LENGTH,
  BACKLIGHT_ON,
  BACKLIGHT_OFF,
  BACKLIGHT_BRIGHTNESS,
  FLASH_KEY_MS,
  FLASH_UNLATCH_MS,
  FLASH_WRONG_MS,
  SETTING_COUNT,  // stored by position: append new settings, never reorder
};

enum class SettingKind : uint8_t { NUMBER, BOOLEAN, TIME };  // TIME = minutes since local midnight, "HH:MM" in JSON

struct SettingDef {
  const char *key;
  const char *label;
  SettingKind kind;
  uint32_t min, max, def;
  const char *unit;
};

const SettingDef &setting_def(size_t id);
// SETTING_COUNT if unknown.
size_t find_setting(const char *key);

class Settings {
 public:
  Settings();
  uint32_t operator[](SettingId id) const { return this->values_[id]; }
  bool valid(size_t id, uint32_t value) const;
  bool set(size_t id, uint32_t value);  // false if out of range
  void load(KvStorage &kv);
  bool save(KvStorage &kv) const;

 private:
  uint32_t values_[SETTING_COUNT];
};

bool parse_time_of_day(const char *text, uint32_t &minutes);
std::string format_time_of_day(uint32_t minutes);

}  // namespace doorcore
