// MQTT side of the terminal. The protocol is described in docs/protocol.md.
#include "core_terminal.h"

#include <algorithm>
#include <cstring>

namespace doorcore {

static constexpr int PROTOCOL_VERSION = 1;
// A retained command is delivered right after subscribing. Nobody is waiting at the door for it.
static constexpr uint32_t IGNORE_UNLATCH_AFTER_CONNECT_MS = 3000;
// Lock Code Manager recognises Zigbee2MQTT locks by this prefix.
static const char *const DEVICE_ID_PREFIX = "zigbee2mqtt_";

static const char *type_name(CodeType type) { return type == CodeType::GUEST ? "guest" : "resident"; }

void record_to_json(const LogRecord &record, JsonObject out) {
  out["event_type"] = event_name(record.event);
  out["seq"] = record.seq;
  out["time"] = record.time;
  out["source"] = source_name(record.source);
  if (record.code_id != 0) {
    out["id"] = record.code_id;
    out["name"] = std::string(record.name);
    out["type"] = type_name(record.type);
  }
  if (record.length != 0)
    out["length"] = record.length;
}

void Terminal::publish_(const std::string &suffix, const JsonDocument &doc, bool retain) {
  if (!this->connected_)
    return;
  std::string payload;
  serializeJson(doc, payload);
  this->host_.publish(suffix, payload, 1, retain);
}

void Terminal::on_connect() {
  this->connected_ = true;
  this->connected_at_ = this->now_;
  // Remove commands somebody published as retained, or they would be repeated on every reconnect.
  this->host_.publish("/set", "", 1, true);
  this->host_.publish("/get", "", 1, true);
  this->publish_discovery_();
  this->publish_info_();
  this->publish_settings_();
  this->publish_codes_();
  this->publish_state_();
  this->last_status_.clear();
  this->restart_log_();
}

// ---- Commands

void Terminal::on_set(const char *payload, size_t len) {
  if (len == 0)
    return;
  JsonDocument doc, reply;
  JsonObject result = reply.to<JsonObject>();
  if (deserializeJson(doc, payload, len) || !doc.is<JsonObject>()) {
    result["ok"] = false;
    result["error"] = "bad_json";
  } else {
    if (!doc["request_id"].isNull())
      result["request_id"] = doc["request_id"];
    this->command(doc.as<JsonObjectConst>(), result, Source::REMOTE);
  }
  this->publish_("/result", reply, false);
}

void Terminal::command(JsonObjectConst root, JsonObject result, Source source) {
  const char *error = "unknown_command";
  if (root["pin_code"].is<JsonObjectConst>()) {
    result["command"] = "pin_code";
    error = this->set_code_(root["pin_code"], result, source);
  } else if (root["settings"].is<JsonObjectConst>()) {
    result["command"] = "settings";
    error = this->set_settings_(root["settings"], source);
  } else if (root["state"].is<const char *>()) {
    result["command"] = "state";
    error = this->set_state_(root["state"], source);
  } else if (root["log_ack"].is<uint32_t>()) {
    result["command"] = "log_ack";
    const uint32_t seq = root["log_ack"];
    if (root["log_id"].is<uint32_t>() && root["log_id"].as<uint32_t>() != this->log_id_) {
      error = "wrong_log_id";
    } else if (seq > this->log_.newest()) {
      error = "bad_value";
    } else {
      error = nullptr;
      if (seq > this->log_acked_) {
        this->log_acked_ = seq;
        this->kv_.save("logack", &seq, sizeof(seq));
        this->restart_log_();
      }
    }
  } else if (root["resume_guests"].is<bool>()) {
    result["command"] = "resume_guests";
    if (root["resume_guests"].as<bool>())
      this->resume_guests_(source);
    error = nullptr;
  }
  result["ok"] = error == nullptr;
  if (error != nullptr)
    result["error"] = error;
}

static bool read_optional(JsonVariantConst value, uint32_t max, uint32_t &out) {
  out = 0;
  if (value.isNull())
    return true;
  if (!value.is<uint32_t>() || value.as<uint32_t>() > max)
    return false;
  out = value;
  return true;
}

// Everything but the number
static bool same_content(const Code &a, const Code &b) {
  return a.valid_from == b.valid_from && a.valid_until == b.valid_until && a.max_uses == b.max_uses && a.uses == b.uses &&
         a.type == b.type && a.enabled == b.enabled && strcmp(a.pin, b.pin) == 0 && strcmp(a.name, b.name) == 0;
}

const char *Terminal::set_code_(JsonObjectConst in, JsonObject result, Source source) {
  if (!in["user"].is<uint32_t>() || in["user"].as<uint32_t>() == 0)
    return "bad_id";
  Code code{};
  code.id = in["user"];
  result["id"] = code.id;

  uint32_t replaces, confirmed;
  if (!read_optional(in["replaces"], UINT32_MAX, replaces) || !read_optional(in["local_change"], UINT32_MAX, confirmed))
    return "bad_value";
  if (source == Source::REMOTE) {
    // Sent before the sender knew what was changed on the page.
    for (uint32_t id : {code.id, replaces}) {
      const uint32_t change = this->changes_.number(id);
      if (change != 0 && change != confirmed)
        return "changed_locally";
    }
  }

  const bool enabled = in["user_enabled"] | true;
  if (in["pin_code"].isNull())
    return enabled ? "pin_missing" : this->delete_code_(code.id, source);
  const char *pin = in["pin_code"].as<const char *>();
  if (pin == nullptr)
    return "bad_pin";  // a number would lose leading zeros
  if (strlen(pin) > MAX_PIN)
    return "bad_length";
  strcpy(code.pin, pin);
  code.enabled = enabled;

  const char *name = in["name"] | "";
  if (strlen(name) > MAX_NAME)
    return "name_too_long";
  strcpy(code.name, name);

  uint32_t max_uses;
  if (!read_optional(in["valid_from"], UINT32_MAX, code.valid_from) ||
      !read_optional(in["valid_until"], UINT32_MAX, code.valid_until) ||
      !read_optional(in["max_uses"], UINT16_MAX, max_uses))
    return "bad_value";
  code.max_uses = max_uses;

  if (in["type"].isNull()) {
    code.type = this->store_.is_guest_style(pin, this->settings_) ? CodeType::GUEST : CodeType::RESIDENT;
  } else if (in["type"] == "guest") {
    code.type = CodeType::GUEST;
  } else if (in["type"] == "resident") {
    code.type = CodeType::RESIDENT;
  } else {
    return "bad_type";
  }

  bool create_only = false;
  if (!in["mode"].isNull()) {
    create_only = in["mode"] == "create";
    if (!create_only && in["mode"] != "replace")
      return "bad_mode";
  }
  const bool open = this->changes_.find(code.id) != nullptr || this->changes_.find(replaces) != nullptr;
  const Code *old = this->store_.find(replaces);
  if (old == nullptr)
    old = this->store_.find(code.id);
  // Changing a code's name or dates must not refill a used-up code; a new PIN starts from zero.
  if (old != nullptr && strcmp(old->pin, code.pin) == 0)
    code.uses = old->uses;
  const bool changed = old == nullptr || !same_content(*old, code);
  const bool same_number = old != nullptr && old->id == code.id;
  if (const char *error = this->store_.check(code, create_only, this->settings_, replaces))
    return error;
  if (!changed && same_number && (source == Source::WEB || !open))
    return nullptr;  // e.g. repeated because the answer got lost; nothing to store or to tell
  if (source == Source::WEB) {
    if (const char *error = this->changes_.record(code.id, false, code.name))
      return error;
  } else {
    // A begun deletion would be finished at the next start and take the new code with it.
    const ChangeStore::Change *change = this->changes_.find(code.id);
    if (change != nullptr && change->deleted && !this->changes_.confirm(code.id))
      return "storage_error";
  }
  if (changed || !same_number) {
    if (const char *error = this->store_.put(code, create_only, this->settings_, replaces)) {
      if (!this->has_code(code.id))
        this->changes_.confirm(code.id);
      return error;
    }
  }
  if (source == Source::REMOTE && (!this->changes_.confirm(code.id) || !this->changes_.confirm(replaces)))
    return "storage_error";
  if (changed)
    this->log_event_(Event::CODE_SAVED, source, &code);
  this->publish_codes_();
  return nullptr;
}

const char *Terminal::delete_code_(uint32_t id, Source source) {
  const Code *found = this->store_.find(id);
  if (found == nullptr && this->changes_.find(id) == nullptr)
    return nullptr;
  if (found != nullptr) {
    const Code old = *found;
    if (source == Source::WEB) {
      if (const char *error = this->changes_.record(id, true, old.name))
        return error;
    }
    if (!this->store_.remove(id))
      return "storage_error";
    this->log_event_(Event::CODE_DELETED, source, &old);
  }
  if (source == Source::REMOTE && !this->changes_.confirm(id))
    return "storage_error";
  this->publish_codes_();
  return nullptr;
}

const char *Terminal::set_settings_(JsonObjectConst in, Source source) {
  Settings changed = this->settings_;
  for (JsonPairConst item : in) {
    const size_t id = find_setting(item.key().c_str());
    if (id == SETTING_COUNT)
      return "unknown_setting";
    uint32_t value;
    switch (setting_def(id).kind) {
      case SettingKind::BOOLEAN:
        if (!item.value().is<bool>())
          return "bad_value";
        value = item.value().as<bool>();
        break;
      case SettingKind::TIME:
        if (!parse_time_of_day(item.value().as<const char *>(), value))
          return "bad_value";
        break;
      default:
        if (!item.value().is<uint32_t>())
          return "bad_value";
        value = item.value();
    }
    if (!changed.set(id, value))
      return "bad_value";
  }
  if (!changed.save(this->kv_))
    return "storage_error";
  this->settings_ = changed;
  if (!changed[LOCKOUT_ENABLED])
    this->lockout_until_ = 0;
  if (!changed[GUEST_LIMIT_ENABLED])
    this->resume_guests_(source);
  this->update_backlight_();
  this->publish_settings_();
  return nullptr;
}

const char *Terminal::set_state_(const char *state, Source source) {
  if (strcmp(state, "LOCK") == 0) {
    if (this->latch_active())
      this->close_latch_();
    return nullptr;
  }
  if (strcmp(state, "UNLOCK") != 0)
    return "bad_value";
  if (!this->settings_[REMOTE_UNLATCH])
    return "remote_unlatch_disabled";
  if (!this->latch_enabled_)
    return "not_set_up";
  // Only messages can be old ones that the broker kept
  if (source == Source::REMOTE && this->now_ - this->connected_at_ < IGNORE_UNLATCH_AFTER_CONNECT_MS)
    return "just_connected";
  this->unlatch_();
  this->log_event_(Event::REMOTE_UNLATCH, source, nullptr);
  this->publish_state_();
  return nullptr;
}

void Terminal::on_get(const char *payload, size_t len) {
  if (len == 0)
    return;
  JsonDocument doc;
  if (deserializeJson(doc, payload, len) || !doc.is<JsonObject>())
    return;
  if (doc["pin_code"]["user"].is<uint32_t>()) {
    this->publish_code_(doc["pin_code"]["user"]);
  } else if (doc["log"]["from"].is<uint32_t>()) {
    // Ask again for records that were already confirmed, e.g. after the archive was lost.
    const uint32_t from = std::max<uint32_t>(doc["log"]["from"].as<uint32_t>(), 1);
    this->log_acked_ = std::min(from - 1, this->log_.newest());
    this->kv_.save("logack", &this->log_acked_, sizeof(this->log_acked_));
    this->restart_log_();
  } else if (doc["log"].is<JsonObject>()) {
    this->restart_log_();  // send unconfirmed records now instead of at the next retry
  } else if (!doc["codes"].isNull()) {
    this->publish_codes_();
  }
}

// ---- State

void Terminal::publish_state_(const Code *used) {
  JsonDocument doc;
  doc["state"] = this->latch_active() ? "UNLOCK" : "LOCK";
  if (used != nullptr) {
    // Not retained: Lock Code Manager would count it as another use after every restart.
    doc["action"] = "keypad_unlock";
    doc["action_source_name"] = "keypad";
    doc["action_user"] = used->id;
  }
  this->publish_("", doc, used == nullptr);
}

void Terminal::publish_code_(uint32_t id) {
  const Code *code = this->store_.find(id);
  JsonDocument doc;
  doc["state"] = this->latch_active() ? "UNLOCK" : "LOCK";
  JsonObject user = doc["users"][std::to_string(id)].to<JsonObject>();
  user["status"] = code == nullptr ? "available" : code->enabled ? "enabled" : "disabled";
  if (code != nullptr)
    user["pin_code"] = std::string(code->pin);
  this->publish_("", doc, false);  // contains the digits, so never retained
}

void Terminal::codes_to_json(JsonArray list, bool with_digits) const {
  for (size_t i = 0; i < MAX_CODES; i++) {
    const Code &code = this->store_.entry(i);
    if (code.id == 0)
      continue;
    JsonObject out = list.add<JsonObject>();
    out["id"] = code.id;
    out["name"] = std::string(code.name);
    out["type"] = type_name(code.type);
    out["enabled"] = code.enabled != 0;
    if (code.valid_from != 0)
      out["valid_from"] = code.valid_from;
    if (code.valid_until != 0)
      out["valid_until"] = code.valid_until;
    if (code.max_uses != 0) {
      out["max_uses"] = code.max_uses;
      out["uses"] = code.uses;
    }
    if (const uint32_t change = this->changes_.number(code.id))
      out["local_change"] = change;
    if (with_digits)
      out["pin_code"] = std::string(code.pin);
  }
}

void Terminal::publish_codes_() {
  JsonDocument doc;
  doc["max_codes"] = MAX_CODES;
  this->codes_to_json(doc["codes"].to<JsonArray>(), false);  // retained, so never with digits
  JsonArray deleted = doc["deleted"].to<JsonArray>();
  for (size_t i = 0; i < ChangeStore::MAX; i++) {
    const auto &change = this->changes_.entry(i);
    if (change.id == 0 || !change.deleted || this->has_code(change.id))  // not deleted yet if the flash failed
      continue;
    JsonObject out = deleted.add<JsonObject>();
    out["id"] = change.id;
    out["name"] = this->changes_.deleted_name(i);
    out["local_change"] = change.change;
  }
  this->publish_("/codes", doc, true);
}

size_t Terminal::open_deletions() const {
  size_t count = 0;
  for (size_t i = 0; i < ChangeStore::MAX; i++)
    count += this->changes_.entry(i).id != 0 && this->changes_.entry(i).deleted;
  return count;
}

bool Terminal::number_old_codes(bool mqtt) {
  static const char *const DONE_KEY = "numbered";
  uint8_t done = 0;
  if (this->kv_.load(DONE_KEY, &done, sizeof(done)) == sizeof(done))
    return true;
  for (size_t i = 0; i < MAX_CODES && !mqtt; i++) {
    const Code code = this->store_.entry(i);
    if (code.id == 0 || code.id >= TEMPORARY_ID)
      continue;
    const uint32_t id = this->changes_.new_id();
    if (this->changes_.record(id, false, code.name) != nullptr || !this->store_.renumber(code.id, id))
      return false;  // continues at the next start
  }
  done = 1;
  return this->kv_.save(DONE_KEY, &done, sizeof(done));
}

void Terminal::settings_to_json(JsonObject out) const {
  for (size_t i = 0; i < SETTING_COUNT; i++) {
    const SettingDef &def = setting_def(i);
    const uint32_t value = this->settings_[static_cast<SettingId>(i)];
    if (def.kind == SettingKind::BOOLEAN) {
      out[def.key] = value != 0;
    } else if (def.kind == SettingKind::TIME) {
      out[def.key] = format_time_of_day(value);
    } else {
      out[def.key] = value;
    }
  }
}

void Terminal::publish_settings_() {
  JsonDocument doc;
  this->settings_to_json(doc.to<JsonObject>());
  this->publish_("/settings", doc, true);
}

void Terminal::capabilities_to_json(JsonObject caps) const {
  caps["keys"] = this->caps_.keys;
  caps["guest_keys"] = this->caps_.guest_keys;
  caps["enter_key"] = this->caps_.enter_key;
  caps["max_codes"] = MAX_CODES;
  if (this->caps_.enter_key)
    caps["min_length"] = MIN_PIN;  // any length from here on; without Enter only guest_length works
  caps["max_length"] = MAX_PIN;
  caps["max_name_bytes"] = MAX_NAME;
  caps["validity"] = true;
  caps["max_uses"] = true;
  caps["log"] = true;
  caps["unlatch_duration"] = true;
  caps["read_back"] = true;
}

void Terminal::publish_info_() {
  JsonDocument doc;
  doc["protocol"] = PROTOCOL_VERSION;
  doc["name"] = this->identity_.name;
  doc["model"] = this->identity_.model;
  doc["firmware"] = this->identity_.firmware;
  this->capabilities_to_json(doc["capabilities"].to<JsonObject>());
  this->publish_("/info", doc, true);
}

void Terminal::status_to_json(JsonObject out) const {
  out["locked_out"] = this->locked_out();
  out["guest_paused"] = this->guest_paused();
  out["clock_valid"] = this->clock_.valid;
  out["log_ok"] = this->log_ok_;
}

void Terminal::publish_status_() {
  JsonDocument doc;
  this->status_to_json(doc.to<JsonObject>());
  std::string payload;
  serializeJson(doc, payload);
  if (payload == this->last_status_)
    return;
  if (this->host_.publish("/state", payload, 1, true))
    this->last_status_ = payload;
}

// ---- Home Assistant discovery

void Terminal::publish_discovery_() {
  if (this->identity_.discovery_prefix.empty())
    return;
  const std::string &base = this->identity_.topic;
  JsonDocument doc;
  JsonObject device = doc["device"].to<JsonObject>();
  device["identifiers"][0] = DEVICE_ID_PREFIX + this->identity_.id;
  if (!this->identity_.mac.empty()) {
    device["connections"][0][0] = "mac";
    device["connections"][0][1] = this->identity_.mac;
  }
  device["name"] = this->identity_.name;
  device["model"] = this->identity_.model;
  device["manufacturer"] = "smartDoorTerminal";
  device["sw_version"] = this->identity_.firmware;
  doc["origin"]["name"] = "smartDoorTerminal";
  doc["availability_topic"] = base + "/status";
  JsonObject components = doc["components"].to<JsonObject>();

  auto add = [&](const char *key, const char *platform, const char *name) {
    JsonObject c = components[key].to<JsonObject>();
    c["platform"] = platform;
    c["unique_id"] = "smartlock_" + this->identity_.id + "_" + key;
    c["name"] = name;
    return c;
  };

  JsonObject lock = add("lock", "lock", nullptr);
  lock["state_topic"] = base;
  lock["command_topic"] = base + "/set";
  lock["payload_lock"] = "{\"state\":\"LOCK\"}";
  lock["payload_unlock"] = "{\"state\":\"UNLOCK\"}";
  lock["value_template"] = "{{ value_json.state }}";
  lock["state_locked"] = "LOCK";
  lock["state_unlocked"] = "UNLOCK";

  JsonObject event = add("access", "event", "Access");
  event["state_topic"] = base + "/event";
  JsonArray types = event["event_types"].to<JsonArray>();
  for (uint8_t i = 1; i <= EVENT_MAX; i++)
    types.add(event_name(static_cast<Event>(i)));

  auto problem = [&](const char *key, const char *name, const char *value) {
    JsonObject c = add(key, "binary_sensor", name);
    c["state_topic"] = base + "/state";
    c["device_class"] = "problem";
    c["entity_category"] = "diagnostic";
    c["value_template"] = value;
  };
  problem("locked_out", "Keypad locked out", "{{ 'ON' if value_json.locked_out else 'OFF' }}");
  problem("guest_paused", "Guest codes paused", "{{ 'ON' if value_json.guest_paused else 'OFF' }}");
  problem("clock", "Clock not set", "{{ 'OFF' if value_json.clock_valid else 'ON' }}");
  problem("log", "Access log failure", "{{ 'OFF' if value_json.log_ok else 'ON' }}");

  JsonObject resume = add("resume_guests", "button", "Resume guest codes");
  resume["command_topic"] = base + "/set";
  resume["payload_press"] = "{\"resume_guests\":true}";

  for (size_t i = 0; i < SETTING_COUNT; i++) {
    const SettingDef &def = setting_def(i);
    const std::string key = def.key;
    const char *platform = def.kind == SettingKind::BOOLEAN ? "switch" : def.kind == SettingKind::TIME ? "text" : "number";
    JsonObject c = add(def.key, platform, def.label);
    c["entity_category"] = "config";
    c["state_topic"] = base + "/settings";
    c["command_topic"] = base + "/set";
    if (def.kind == SettingKind::BOOLEAN) {
      c["value_template"] = "{{ 'ON' if value_json." + key + " else 'OFF' }}";
      c["state_on"] = "ON";
      c["state_off"] = "OFF";
      c["payload_on"] = "{\"settings\":{\"" + key + "\":true}}";
      c["payload_off"] = "{\"settings\":{\"" + key + "\":false}}";
      continue;
    }
    c["value_template"] = "{{ value_json." + key + " }}";
    if (def.kind == SettingKind::TIME) {
      c["command_template"] = "{\"settings\":{\"" + key + "\":\"{{ value }}\"}}";
      c["pattern"] = "([01][0-9]|2[0-3]):[0-5][0-9]";
      c["min"] = 5;
      c["max"] = 5;
    } else {
      c["command_template"] = "{\"settings\":{\"" + key + "\":{{ value | int }}}}";
      c["min"] = def.min;
      c["max"] = def.max;
      c["mode"] = "box";
      if (def.unit != nullptr)
        c["unit_of_measurement"] = def.unit;
    }
  }
  std::string payload;
  serializeJson(doc, payload);
  this->host_.publish_absolute(this->identity_.discovery_prefix + "/device/" + this->identity_.id + "/config", payload,
                               true);
}

}  // namespace doorcore
