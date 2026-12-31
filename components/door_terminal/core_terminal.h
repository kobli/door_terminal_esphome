#pragma once
// The complete terminal: keypad entry, access decision, lockouts, latch, backlight, log and MQTT protocol.

#include "core_settings.h"
#include "core_store.h"
#include "core_types.h"

#include <ArduinoJson.h>

namespace doorcore {

// Everything the terminal needs from its surroundings.
class Host {
 public:
  virtual ~Host() = default;
  // suffix is appended to the device topic ("" = the device topic itself). False if it could not be handed over.
  virtual bool publish(const std::string &suffix, const std::string &payload, uint8_t qos, bool retain) = 0;
  // Publishes to an absolute topic, used for Home Assistant discovery.
  virtual bool publish_absolute(const std::string &topic, const std::string &payload, bool retain) = 0;
  // The host must switch the latch off by itself after max_ms, even if the main loop hangs.
  virtual void latch(bool on, uint32_t max_ms) = 0;
  virtual void backlight(uint8_t percent) = 0;
  virtual uint32_t random() = 0;
};

void record_to_json(const LogRecord &record, JsonObject out);

struct Identity {
  std::string id;            // unique device ID, also in the MQTT topic
  std::string name;          // shown in Home Assistant
  std::string model{"Smart door terminal"};
  std::string firmware;
  std::string mac;           // "aa:bb:cc:dd:ee:ff" or empty
  std::string topic;         // device topic, e.g. smartlock/front-door
  std::string discovery_prefix{"homeassistant"};  // empty = no discovery
};

class Terminal {
 public:
  Terminal(Host &host, KvStorage &kv, FlashRegion &flash, Capabilities caps, Identity identity)
      : host_(host), kv_(kv), caps_(std::move(caps)), identity_(std::move(identity)), store_(kv, caps_), changes_(kv), log_(flash) {}

  void setup(uint64_t now_ms);
  void loop(uint64_t now_ms, const Clock &clock);
  void key(char key);

  void on_connect();
  void on_disconnect() { this->connected_ = false; }
  // Messages on <device topic>/set and <device topic>/get.
  void on_set(const char *payload, size_t len);
  void on_get(const char *payload, size_t len);

  // One command, as in /set. Fills in the answer.
  void command(JsonObjectConst in, JsonObject result, Source source);

  // Until the relay type is known the latch must not be driven, so the keypad and unlatching are off.
  void set_latch_enabled(bool enabled) { this->latch_enabled_ = enabled; }
  // Once, for codes of older firmware: those made on its page have numbers that Home Assistant may use for other codes.
  // Without MQTT all codes count as made here, so they get temporary numbers. Call it after setup().
  bool number_old_codes(bool mqtt);
  size_t code_count() const { return this->store_.count(); }
  bool has_code(uint32_t id) const { return this->store_.find(id) != nullptr; }
  uint32_t new_code_id() const { return this->changes_.new_id(); }
  // Codes deleted on the page that Home Assistant does not know about yet
  size_t open_deletions() const;
  std::vector<LogRecord> log_before(uint32_t before, size_t max) { return this->log_.read_before(before, max); }
  uint32_t oldest_log() const { return this->log_.oldest(); }
  void codes_to_json(JsonArray out, bool with_digits) const;
  void settings_to_json(JsonObject out) const;
  void status_to_json(JsonObject out) const;
  void capabilities_to_json(JsonObject out) const;

  const Settings &settings() const { return this->settings_; }
  uint32_t time() const { return this->clock_.valid ? this->clock_.utc : 0; }
  bool latch_active() const { return this->latch_until_ != 0; }
  bool locked_out() const { return this->lockout_until_ != 0; }
  bool guest_paused() const { return this->guest_paused_until_ != 0; }
  uint8_t backlight_level() const { return this->backlight_; }
  bool log_ok() const { return this->log_ok_; }

 private:
  // access decision
  void submit_();
  void fail_(Event event, const Code *code, uint8_t length, bool guest_style, bool counts);
  bool counts_as_guest_(const char *pin) const;
  void unlatch_();
  void close_latch_();
  void resume_guests_(Source source);
  void clear_entry_();
  void flash_(SettingId duration);
  void update_backlight_();

  // log
  void log_event_(Event event, Source source, const Code *code, uint8_t length = 0);
  void send_log_();
  void restart_log_();

  // protocol
  const char *set_code_(JsonObjectConst code, JsonObject result, Source source);
  const char *delete_code_(uint32_t id, Source source);
  const char *set_settings_(JsonObjectConst settings, Source source);
  const char *set_state_(const char *state, Source source);
  void publish_(const std::string &suffix, const JsonDocument &doc, bool retain);
  void publish_state_(const Code *used = nullptr);
  void publish_code_(uint32_t id);
  void publish_codes_();
  void publish_settings_();
  void publish_info_();
  void publish_status_();
  void publish_discovery_();

  Host &host_;
  KvStorage &kv_;
  Capabilities caps_;
  Identity identity_;
  Settings settings_;
  CodeStore store_;
  ChangeStore changes_;
  LogStore log_;
  bool log_ok_{false};

  uint64_t now_{1};
  Clock clock_;
  bool connected_{false};
  bool latch_enabled_{true};
  uint64_t connected_at_{0};

  char entry_[MAX_PIN + 2]{};
  uint8_t entry_len_{0};
  uint64_t entry_deadline_{0};

  // Deadlines in ms since boot; 0 = not active.
  uint64_t latch_until_{0};
  uint64_t flash_until_{0};
  uint64_t lockout_until_{0};
  uint64_t guest_paused_until_{0};
  uint64_t last_failure_{0};
  uint32_t failures_{0};
  uint32_t lockouts_{0};
  std::vector<uint64_t> guest_failures_;
  uint8_t backlight_{255};

  uint32_t log_id_{0};
  uint32_t log_acked_{0};
  uint32_t log_sent_{0};
  uint64_t log_retry_at_{0};
  uint32_t log_retry_ms_{0};
  std::string last_status_;
};

}  // namespace doorcore
