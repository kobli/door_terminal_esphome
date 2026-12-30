#include "core_config.h"

#include <cstring>
#include <vector>

namespace doorcore {

static const char *const KEY = "config";
static constexpr size_t MAX_STORED = 8192;
static constexpr size_t MAX_CA = 4096;
static constexpr size_t MAX_LABEL = 64;  // bytes, not characters
static constexpr int32_t MAX_OFFSET = 15 * 3600;

static std::string text(JsonVariantConst value) { return value.is<const char *>() ? value.as<const char *>() : ""; }

static bool printable(const std::string &value) {
  for (unsigned char c : value) {
    if (c < 0x20 || c == 0x7F)
      return false;
  }
  return true;
}

static bool ascii(const std::string &value) {
  for (unsigned char c : value) {
    if (c < 0x20 || c > 0x7E)
      return false;
  }
  return true;
}

static bool valid_mqtt_name(const std::string &name) {
  return !name.empty() && name.size() <= 32 &&
         name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == std::string::npos;
}

static bool valid_name(const std::string &name) {
  if (name.empty() || name.size() > 31 || name.front() == '-' || name.back() == '-')
    return false;
  return name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string::npos;
}

// ---- Time zone

static void rule_to_json(const TimezoneRule &rule, JsonArray out) {
  for (int32_t value : {int32_t(rule.type), int32_t(rule.month), int32_t(rule.week), int32_t(rule.weekday),
                        int32_t(rule.day), rule.time})
    out.add(value);
}

static bool rule_from_json(JsonArrayConst in, TimezoneRule &rule) {
  int32_t v[6];
  if (in.size() != 6)
    return false;
  for (size_t i = 0; i < 6; i++) {
    if (!in[i].is<int32_t>())
      return false;
    v[i] = in[i];
  }
  // POSIX allows changes up to a week before or after the day
  if (v[0] < 1 || v[0] > 3 || v[5] < -167 * 3600 || v[5] > 167 * 3600)
    return false;
  if (v[0] == 1 && (v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 5 || v[3] < 0 || v[3] > 6))
    return false;
  if (v[0] != 1 && (v[4] < (v[0] == 2 ? 1 : 0) || v[4] > 365))
    return false;
  rule = v[0] == 1 ? TimezoneRule{1, uint8_t(v[1]), uint8_t(v[2]), uint8_t(v[3]), 0, v[5]}
                   : TimezoneRule{uint8_t(v[0]), 0, 0, 0, uint16_t(v[4]), v[5]};
  return true;
}

static void timezone_to_json(const Timezone &tz, JsonObject out) {
  out["name"] = tz.name;
  out["offset"] = tz.offset;
  if (tz.start.type != 0) {
    out["summer"] = tz.summer_offset;
    rule_to_json(tz.start, out["start"].to<JsonArray>());
    rule_to_json(tz.end, out["end"].to<JsonArray>());
  }
}

static bool timezone_from_json(JsonObjectConst in, Timezone &out) {
  Timezone tz;
  tz.name = text(in["name"]);
  if (tz.name.empty() || tz.name.size() > 48 || !ascii(tz.name) || !in["offset"].is<int32_t>())
    return false;
  tz.offset = in["offset"];
  tz.summer_offset = tz.offset;
  if (!in["start"].isNull() || !in["end"].isNull()) {
    if (!in["summer"].is<int32_t>() || !rule_from_json(in["start"], tz.start) || !rule_from_json(in["end"], tz.end))
      return false;
    tz.summer_offset = in["summer"];
  }
  for (int32_t offset : {tz.offset, tz.summer_offset}) {
    if (offset < -MAX_OFFSET || offset > MAX_OFFSET)
      return false;
  }
  out = tz;
  return true;
}

// ---- Storage

void Config::load(KvStorage &kv) {
  *this = Config{};
  std::vector<char> data(MAX_STORED);
  const size_t len = kv.load(KEY, data.data(), data.size());
  JsonDocument doc;
  if (len == 0 || deserializeJson(doc, data.data(), len))
    return;
  this->name = text(doc["name"]);
  this->label = text(doc["label"]);
  this->password = text(doc["password"]);
  this->wifi_ssid = text(doc["ssid"]);
  this->wifi_password = text(doc["wifi_password"]);
  timezone_from_json(doc["timezone"], this->timezone);
  const uint8_t relay = doc["relay"] | 0;
  this->relay = relay <= 2 ? static_cast<Relay>(relay) : Relay::UNKNOWN;
  JsonObjectConst mqtt = doc["mqtt"];
  this->mqtt.host = text(mqtt["host"]);
  this->mqtt.name = text(mqtt["name"]);
  if (this->mqtt.enabled() && this->mqtt.name.empty())
    this->mqtt.name = this->name;  // firmware that had only one name
  this->mqtt.port = mqtt["port"] | 0;
  this->mqtt.username = text(mqtt["username"]);
  this->mqtt.password = text(mqtt["password"]);
  this->mqtt.tls = mqtt["tls"] | false;
  this->mqtt.ca = text(mqtt["ca"]);
  this->clear_codes = doc["clear_codes"] | false;
}

bool Config::save(KvStorage &kv) const {
  JsonDocument doc;
  doc["name"] = this->name;
  doc["label"] = this->label;
  doc["password"] = this->password;
  doc["ssid"] = this->wifi_ssid;
  doc["wifi_password"] = this->wifi_password;
  if (!this->timezone.name.empty())
    timezone_to_json(this->timezone, doc["timezone"].to<JsonObject>());
  doc["relay"] = static_cast<uint8_t>(this->relay);
  if (this->mqtt.enabled()) {
    JsonObject mqtt = doc["mqtt"].to<JsonObject>();
    mqtt["host"] = this->mqtt.host;
    mqtt["name"] = this->mqtt.name;
    mqtt["port"] = this->mqtt.port;
    mqtt["username"] = this->mqtt.username;
    mqtt["password"] = this->mqtt.password;
    mqtt["tls"] = this->mqtt.tls;
    mqtt["ca"] = this->mqtt.ca;
  }
  if (this->clear_codes)
    doc["clear_codes"] = true;
  std::string data;
  serializeJson(doc, data);
  return !doc.overflowed() && data.size() <= MAX_STORED && kv.save(KEY, data.data(), data.size());
}

// ---- Changes from the page

static const char *change_mqtt(JsonVariantConst in, MqttConfig &mqtt, const std::string &default_name) {
  if (in.isNull()) {
    mqtt = MqttConfig{};
    return nullptr;
  }
  if (!in.is<JsonObjectConst>())
    return "bad_value";
  const MqttConfig old = mqtt;
  if (!in["host"].isUnbound())
    mqtt.host = text(in["host"]);
  if (mqtt.host.empty() || mqtt.host.size() > 128 || !ascii(mqtt.host) ||
      mqtt.host.find_first_of(" /@") != std::string::npos)
    return "bad_mqtt_host";
  if (!in["name"].isUnbound())
    mqtt.name = text(in["name"]);
  if (mqtt.name.empty())
    mqtt.name = default_name;
  if (!valid_mqtt_name(mqtt.name))
    return "bad_mqtt_name";
  if (!in["tls"].isUnbound()) {
    if (!in["tls"].is<bool>())
      return "bad_value";
    mqtt.tls = in["tls"];
  }
  if (!in["port"].isUnbound()) {
    if (!in["port"].is<uint16_t>() || in["port"].as<uint16_t>() == 0)
      return "bad_mqtt_port";
    mqtt.port = in["port"];
  } else if (mqtt.port == 0) {
    mqtt.port = mqtt.tls ? 8883 : 1883;
  }
  if (!in["username"].isUnbound())
    mqtt.username = text(in["username"]);
  if (!in["password"].isUnbound()) {
    mqtt.password = text(in["password"]);
  } else if (!old.password.empty() && (mqtt.host != old.host || mqtt.port != old.port || (old.tls && !mqtt.tls))) {
    return "mqtt_password_missing";  // never send a stored password somewhere else, or now unencrypted, unasked
  }
  if (!in["ca"].isUnbound())
    mqtt.ca = text(in["ca"]);
  if (mqtt.username.size() > 128 || mqtt.password.size() > 128 || !printable(mqtt.username) || !printable(mqtt.password))
    return "bad_mqtt_login";
  if (mqtt.tls && (mqtt.ca.size() > MAX_CA || mqtt.ca.find("-----BEGIN CERTIFICATE-----") == std::string::npos ||
                   mqtt.ca.find("-----END CERTIFICATE-----") == std::string::npos ||
                   mqtt.ca.find("PRIVATE KEY") != std::string::npos))
    return "bad_mqtt_ca";
  return nullptr;
}

const char *Config::change(JsonObjectConst in) {
  Config next = *this;
  if (!in["name"].isUnbound()) {
    next.name = text(in["name"]);
    if (!valid_name(next.name))
      return "bad_name";
  }
  if (!in["display_name"].isUnbound()) {
    next.label = text(in["display_name"]);
    if (next.label.size() > MAX_LABEL || !printable(next.label))
      return "bad_display_name";
  }
  if (!in["password"].isUnbound()) {
    next.password = text(in["password"]);
    // 63 is the longest password a hotspot can have
    if (next.password.size() < 10 || next.password.size() > 63 || !ascii(next.password))
      return "bad_password";
  }
  if (!in["wifi"].isUnbound()) {
    const std::string ssid = text(in["wifi"]["ssid"]);
    if (ssid.empty() || ssid.size() > 32)
      return "bad_ssid";
    if (!in["wifi"]["password"].isUnbound()) {
      next.wifi_password = text(in["wifi"]["password"]);
    } else if (ssid != this->wifi_ssid) {
      return "wifi_password_missing";
    }
    next.wifi_ssid = ssid;
    const size_t len = next.wifi_password.size();
    if (len != 0 && (len < 8 || len > 63 || !ascii(next.wifi_password)))
      return "bad_wifi_password";
  }
  if (!in["timezone"].isUnbound() && !timezone_from_json(in["timezone"], next.timezone))
    return "bad_timezone";
  if (!in["relay"].isUnbound()) {
    if (in["relay"] == "high") {
      next.relay = Relay::ACTIVE_HIGH;
    } else if (in["relay"] == "low") {
      next.relay = Relay::ACTIVE_LOW;
    } else {
      return "bad_relay";
    }
  }
  if (!in["mqtt"].isUnbound()) {
    if (const char *error = change_mqtt(in["mqtt"], next.mqtt, next.name))
      return error;
  }
  if (next.password.empty())
    return "password_missing";
  if (next.wifi_ssid.empty())
    return "bad_ssid";
  if (next.timezone.name.empty())
    return "bad_timezone";
  if (next.relay == Relay::UNKNOWN)
    return "bad_relay";
  if (next.mqtt.enabled() && !this->mqtt.enabled())
    next.clear_codes = true;
  *this = next;
  return nullptr;
}

void Config::to_json(JsonObject out) const {
  out["name"] = this->name;
  out["display_name"] = this->label;
  out["password_set"] = !this->password.empty();
  out["ssid"] = this->wifi_ssid;
  out["timezone"] = this->timezone.name;
  if (this->relay != Relay::UNKNOWN)
    out["relay"] = this->relay == Relay::ACTIVE_LOW ? "low" : "high";
  if (this->mqtt.enabled()) {
    JsonObject mqtt = out["mqtt"].to<JsonObject>();
    mqtt["host"] = this->mqtt.host;
    mqtt["name"] = this->mqtt.name;
    mqtt["port"] = this->mqtt.port;
    mqtt["username"] = this->mqtt.username;
    mqtt["password_set"] = !this->mqtt.password.empty();
    mqtt["tls"] = this->mqtt.tls;
    mqtt["ca"] = this->mqtt.ca;  // public
  }
}

std::string device_id(const Config &config, const std::string &name) {
  return config.mqtt.enabled() && !config.mqtt.name.empty() ? config.mqtt.name : name;
}

std::string display_name(const Config &config, const std::string &name) {
  if (!config.label.empty())
    return config.label;
  std::string out = name;
  for (char &c : out) {
    if (c == '-')
      c = ' ';
  }
  if (!out.empty() && out[0] >= 'a' && out[0] <= 'z')
    out[0] -= 'a' - 'A';
  return out;
}

// ---- Provisioning

void Provisioning::begin(const Config &config, uint64_t now_ms) {
  uint8_t flag = 0;
  const bool requested = this->kv_.load("hotspot", &flag, sizeof(flag)) == sizeof(flag);
  if (requested)
    this->kv_.erase("hotspot");  // once only
  this->configured_ = config.configured();
  this->hotspot_ = requested || !this->configured_;
  this->proven_ = this->kv_.load("wifiok", &flag, sizeof(flag)) == sizeof(flag);
  this->started_ = now_ms;
}

bool Provisioning::request_hotspot() {
  const uint8_t flag = 1;
  return this->kv_.save("hotspot", &flag, sizeof(flag));
}

bool Provisioning::loop(uint64_t now_ms, bool wifi_connected) {
  const uint64_t elapsed = now_ms - this->started_;
  if (this->hotspot_)
    return this->configured_ && elapsed >= HOTSPOT_MS;
  if (this->proven_)
    return false;
  if (wifi_connected) {
    const uint8_t flag = 1;
    this->proven_ = true;  // from now on the hotspot opens only with the button: jamming the Wi-Fi must not open it
    this->kv_.save("wifiok", &flag, sizeof(flag));
    return false;
  }
  if (elapsed < FIRST_CONNECT_MS)
    return false;
  this->started_ = now_ms;  // if the request cannot be stored, try again later instead of restarting forever
  return this->request_hotspot();
}

}  // namespace doorcore
