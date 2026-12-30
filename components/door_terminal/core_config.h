#pragma once
// What is set on the web page: name, passwords, Wi-Fi, time zone, relay and MQTT. Also decides when the hotspot is open.

#include "core_types.h"

#include <ArduinoJson.h>

namespace doorcore {

enum class Relay : uint8_t { UNKNOWN = 0, ACTIVE_HIGH = 1, ACTIVE_LOW = 2 };

struct TimezoneRule {
  uint8_t type{0};  // 0 = no summer time, 1 = month/week/day of week, 2 = day 1-365 without 29 Feb, 3 = day 0-365
  uint8_t month{0}, week{0}, weekday{0};
  uint16_t day{0};
  int32_t time{0};  // seconds after local midnight
};

struct Timezone {
  std::string name;  // IANA name for the page, e.g. Europe/Prague
  int32_t offset{0}, summer_offset{0};  // seconds, positive = west of Greenwich, as in POSIX
  TimezoneRule start, end;
};

struct MqttConfig {
  // The terminal is smartlock/<name>. Kept apart from its other names: a new one is a new device in Home Assistant.
  std::string name;
  std::string host, username, password, ca;
  uint16_t port{0};
  bool tls{false};
  bool enabled() const { return !this->host.empty(); }
};

struct Config {
  std::string name;      // network address <name>.local, made from the label by the page; empty = the default name
  std::string label;     // display name; empty = made from the name
  std::string password;  // for the page and, after the setup, the hotspot. Empty = not set up yet
  std::string wifi_ssid, wifi_password;
  Timezone timezone;
  Relay relay{Relay::UNKNOWN};
  MqttConfig mqtt;
  // Set together with MQTT and done at the next start, so a power cut cannot leave codes of two managers mixed.
  bool clear_codes{false};

  bool configured() const { return !this->password.empty(); }

  void load(KvStorage &kv);
  bool save(KvStorage &kv) const;
  // Applies a request from the page. Missing fields stay as they are. Returns nullptr or an error; then nothing changed.
  const char *change(JsonObjectConst in);
  // Never contains passwords, only whether they are set.
  void to_json(JsonObject out) const;
};

// The device in MQTT
std::string device_id(const Config &config, const std::string &name);
// The label, or a name made from the technical one: "front-door" becomes "Front door"
std::string display_name(const Config &config, const std::string &name);

// Decides between hotspot and normal operation, and when to restart into the other one.
class Provisioning {
 public:
  static constexpr uint32_t FIRST_CONNECT_MS = 90000;
  static constexpr uint32_t HOTSPOT_MS = 600000;

  explicit Provisioning(KvStorage &kv) : kv_(kv) {}
  void begin(const Config &config, uint64_t now_ms);
  bool hotspot() const { return this->hotspot_; }
  // True when the device should restart.
  bool loop(uint64_t now_ms, bool wifi_connected);
  // Opens the hotspot at the next start.
  bool request_hotspot();
  // New Wi-Fi settings have to prove themselves again.
  void forget_wifi() { this->kv_.erase("wifiok"); }

 private:
  KvStorage &kv_;
  bool hotspot_{false}, configured_{false}, proven_{false};
  uint64_t started_{0};
};

}  // namespace doorcore
