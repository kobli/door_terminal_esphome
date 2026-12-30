#include "core_settings.h"

#include <cstdio>
#include <cstring>

namespace doorcore {

static const SettingDef DEFS[SETTING_COUNT] = {
    {"unlatch_seconds", "Unlatch time", SettingKind::NUMBER, 1, 30, 5, "s"},
    {"remote_unlatch", "Remote unlatch", SettingKind::BOOLEAN, 0, 1, 1, nullptr},
    {"lockout_enabled", "Lockout", SettingKind::BOOLEAN, 0, 1, 1, nullptr},
    {"lockout_failures", "Lockout after failures", SettingKind::NUMBER, 1, 50, 5, nullptr},
    {"lockout_seconds", "Lockout time", SettingKind::NUMBER, 1, 3600, 60, "s"},
    {"lockout_max_seconds", "Longest lockout", SettingKind::NUMBER, 1, 86400, 300, "s"},
    {"guest_limit_enabled", "Guest code limit", SettingKind::BOOLEAN, 0, 1, 1, nullptr},
    {"guest_limit_failures", "Pause guest codes after failures", SettingKind::NUMBER, 1, 100, 10, nullptr},
    {"guest_limit_hours", "Guest limit period", SettingKind::NUMBER, 1, 168, 24, "h"},
    // With an Enter key the two lengths are only suggestions for new codes. The keys are part of the protocol.
    {"guest_length", "Length of new guest codes", SettingKind::NUMBER, MIN_PIN, MAX_PIN, 5, nullptr},
    {"resident_min_length", "Length of new resident codes", SettingKind::NUMBER, MIN_PIN, MAX_PIN, 6, nullptr},
    {"backlight_on", "Backlight on at", SettingKind::TIME, 0, 1439, 20 * 60, nullptr},
    {"backlight_off", "Backlight off at", SettingKind::TIME, 0, 1439, 7 * 60, nullptr},
    {"backlight_brightness", "Backlight brightness", SettingKind::NUMBER, 1, 100, 100, "%"},
    {"flash_key_ms", "Backlight signal: key", SettingKind::NUMBER, 0, 5000, 100, "ms"},
    {"flash_unlatch_ms", "Backlight signal: unlatch", SettingKind::NUMBER, 0, 30000, 1000, "ms"},
    {"flash_wrong_ms", "Backlight signal: wrong code", SettingKind::NUMBER, 0, 30000, 300, "ms"},
};

static const char *const KEY = "settings";

const SettingDef &setting_def(size_t id) { return DEFS[id]; }

size_t find_setting(const char *key) {
  size_t id = 0;
  while (id < SETTING_COUNT && strcmp(DEFS[id].key, key) != 0)
    id++;
  return id;
}

Settings::Settings() {
  for (size_t i = 0; i < SETTING_COUNT; i++)
    this->values_[i] = DEFS[i].def;
}

bool Settings::valid(size_t id, uint32_t value) const {
  return id < SETTING_COUNT && value >= DEFS[id].min && value <= DEFS[id].max;
}

bool Settings::set(size_t id, uint32_t value) {
  if (!this->valid(id, value))
    return false;
  this->values_[id] = value;
  return true;
}

void Settings::load(KvStorage &kv) {
  // Older firmware stored fewer values; the rest keep their defaults. Room for newer firmware's longer list.
  uint32_t stored[SETTING_COUNT + 32];
  const size_t count = kv.load(KEY, stored, sizeof(stored)) / sizeof(uint32_t);
  for (size_t i = 0; i < count && i < SETTING_COUNT; i++)
    this->set(i, stored[i]);
}

bool Settings::save(KvStorage &kv) const { return kv.save(KEY, this->values_, sizeof(this->values_)); }

bool parse_time_of_day(const char *text, uint32_t &minutes) {
  if (text == nullptr || strlen(text) < 5 || text[2] != ':')
    return false;
  for (int i : {0, 1, 3, 4}) {
    if (text[i] < '0' || text[i] > '9')
      return false;
  }
  if (text[5] != '\0' && text[5] != ':')  // "HH:MM:SS" is accepted, seconds are dropped
    return false;
  const uint32_t hour = (text[0] - '0') * 10 + (text[1] - '0');
  const uint32_t minute = (text[3] - '0') * 10 + (text[4] - '0');
  if (hour > 23 || minute > 59)
    return false;
  minutes = hour * 60 + minute;
  return true;
}

std::string format_time_of_day(uint32_t minutes) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%02u:%02u", static_cast<unsigned>(minutes / 60 % 24),
           static_cast<unsigned>(minutes % 60));
  return buf;
}

}  // namespace doorcore
