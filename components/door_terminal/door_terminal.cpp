#include "door_terminal.h"

#include "esphome/components/esp32/gpio.h"
#include "esphome/components/time/posix_tz.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/version.h"

#include <esp_ota_ops.h>
#include <mqtt_client.h>

namespace esphome::door_terminal {

static const char *const TAG = "door_terminal";
static constexpr size_t OUTBOX_LIMIT = 40;
static constexpr uint32_t CONFIRM_FIRMWARE_MS = 60000;
static constexpr uint32_t SCAN_INTERVAL_MS = 10;
// A few metres of cable need some 20-30 us to settle with the weak pull-ups of the chip. Read earlier, the edge on a row
// shows up on the column next to it in the cable and looks like a second key.
static constexpr uint32_t ROW_SETTLE_US = 100;

// ESPHome decides between plain and encrypted MQTT when it is compiled. Here it is a setting, so the firmware is built
// with TLS and __wrap_esp_mqtt_client_init() below changes the rest. If that ever fails, the connection uses TLS.
static bool s_mqtt_tls = true;
static const char *s_mqtt_ca = "";

// ---- Storage

bool NvsStorage::open() { return nvs_open("door_terminal", NVS_READWRITE, &this->handle_) == ESP_OK; }

size_t NvsStorage::load(const char *key, void *data, size_t max_len) {
  size_t len = max_len;
  return nvs_get_blob(this->handle_, key, data, &len) == ESP_OK ? len : 0;
}

bool NvsStorage::save(const char *key, const void *data, size_t len) {
  return nvs_set_blob(this->handle_, key, data, len) == ESP_OK && nvs_commit(this->handle_) == ESP_OK;
}

bool NvsStorage::erase(const char *key) {
  const esp_err_t err = nvs_erase_key(this->handle_, key);
  return err == ESP_ERR_NVS_NOT_FOUND || (err == ESP_OK && nvs_commit(this->handle_) == ESP_OK);
}

bool LogPartition::open() {
  // Type and subtype match add_partition() in __init__.py
  this->partition_ = esp_partition_find_first(static_cast<esp_partition_type_t>(0x40),
                                              static_cast<esp_partition_subtype_t>(0x00), "doorlog");
  return this->partition_ != nullptr;
}

bool LogPartition::read(size_t offset, void *data, size_t len) {
  return esp_partition_read(this->partition_, offset, data, len) == ESP_OK;
}

bool LogPartition::write(size_t offset, const void *data, size_t len) {
  return esp_partition_write(this->partition_, offset, data, len) == ESP_OK;
}

bool LogPartition::erase_sector(size_t offset) {
  return esp_partition_erase_range(this->partition_, offset, SECTOR) == ESP_OK;
}

// ---- Component

void DoorTerminal::setup() {
  // The latch pin is not touched before the relay type is known: a wrong guess could open the door.
  // Switches the latch off even if the main loop is stuck. Without it the door could stay open.
  esp_timer_create_args_t args{};
  args.callback = [](void *self) { static_cast<DoorTerminal *>(self)->latch_pin_->digital_write(false); };
  args.arg = this;
  args.name = "door_latch";
  if (esp_timer_create(&args, &this->latch_timer_) != ESP_OK) {
    this->mark_failed(LOG_STR("Latch timer could not be created"));
    return;
  }
  if (!this->nvs_.open()) {
    this->mark_failed(LOG_STR("Code storage could not be opened"));
    return;
  }
  if (!this->log_partition_.open())
    ESP_LOGE(TAG, "Log partition not found: flash once over USB. Access is not being logged.");

  this->config_.load(this->nvs_);
  if (this->config_.relay != doorcore::Relay::UNKNOWN) {
    static_cast<esp32::ESP32InternalGPIOPin *>(this->latch_pin_)
        ->set_inverted(this->config_.relay == doorcore::Relay::ACTIVE_LOW);
    this->latch_pin_->digital_write(false);  // before it becomes an output, so the relay does not even click
    this->latch_pin_->setup();
    this->latch_pin_->digital_write(false);
    this->latch_ready_ = true;
  }
  this->button_pin_->setup();
  if (this->led_pin_ != nullptr)
    this->led_pin_->setup();
  this->provisioning_.begin(this->config_, millis_64());

  char mac[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  this->identity_.mac = get_mac_address_pretty_into_buffer(mac);
  char plain_mac[MAC_ADDRESS_BUFFER_SIZE];
  get_mac_address_into_buffer(plain_mac);
  this->default_name_ = std::string("door-terminal-") + (plain_mac + 6);  // the last six digits
  this->network_name_ = this->config_.name.empty() ? this->default_name_ : this->config_.name;
  this->identity_.id = doorcore::device_id(this->config_, this->network_name_);
  this->identity_.name = doorcore::display_name(this->config_, this->network_name_);
  char built[Application::BUILD_TIME_STR_SIZE];
  App.get_build_time_string(built);
  this->identity_.firmware = std::string(built).substr(0, 16) + " (ESPHome " ESPHOME_VERSION ")";
  this->identity_.topic = "smartlock/" + this->identity_.id;
  this->identity_.discovery_prefix = mqtt::global_mqtt_client->get_discovery_info().prefix;
  // Both strings live as long as the program
  App.pre_setup(this->network_name_.c_str(), this->network_name_.size(), this->identity_.name.c_str(),
                this->identity_.name.size());
  this->start_network_();

  this->terminal_ =
      std::make_unique<doorcore::Terminal>(*this, this->nvs_, this->log_partition_, this->caps_, this->identity_);
  this->terminal_->setup(millis_64());
  this->terminal_->set_latch_enabled(this->latch_ready_);
  this->terminal_->number_old_codes(this->config_.mqtt.enabled());
  this->api_ = std::make_unique<doorcore::WebApi>(*this, this->nvs_, *this->terminal_, this->config_, this->provisioning_,
                                                  this->provisioning_.hotspot());
  this->web_->prepare(this->api_.get(), &this->nvs_, this->config_, this->network_name_, this->provisioning_.hotspot());
  this->web_->set_on_action([this](doorcore::WebResponse::Then then) {
    this->erase_ = then == doorcore::WebResponse::Then::FACTORY_RESET;
    this->restart_soon_();
  });

  this->setup_keypad_();
  if (this->config_.mqtt.enabled() && !this->provisioning_.hotspot())
    this->start_mqtt_();
}

void DoorTerminal::start_network_() {
  const auto &tz = this->config_.timezone;
  auto rule = [](const doorcore::TimezoneRule &in) {
    time::DSTRule out{};
    out.type = in.type == 1   ? time::DSTRuleType::MONTH_WEEK_DAY
               : in.type == 2 ? time::DSTRuleType::JULIAN_NO_LEAP
               : in.type == 3 ? time::DSTRuleType::DAY_OF_YEAR
                              : time::DSTRuleType::NONE;
    out.time_seconds = in.time;
    out.day = in.day;
    out.month = in.month;
    out.week = in.week;
    out.day_of_week = in.weekday;
    return out;
  };
  time::set_global_tz({tz.offset, tz.summer_offset, rule(tz.start), rule(tz.end)});

  // Wi-Fi is not enabled at boot but in DoorWeb::setup(). wifi's own setup() picks the place of its stored login by whether
  // a network is set: with one it never finds a login that older firmware stored. So the hotspot sets a placeholder, which
  // is removed before Wi-Fi starts.
  wifi::WiFiAP station;
  if (this->provisioning_.hotspot()) {
    wifi::WiFiAP hotspot;
    hotspot.set_ssid(this->network_name_);
    hotspot.set_password(this->config_.configured() ? this->config_.password : std::string(this->hotspot_password_));
    wifi::global_wifi_component->set_ap(hotspot);
    station.set_ssid("none");
    ESP_LOGI(TAG, "Setup hotspot '%s', page at http://192.168.4.1", this->network_name_.c_str());
  } else {
    station.set_ssid(this->config_.wifi_ssid);
    station.set_password(this->config_.wifi_password);
  }
  wifi::global_wifi_component->set_sta(station);
}

void DoorTerminal::start_mqtt_() {
  auto *client = mqtt::global_mqtt_client;
  const auto &mqtt = this->config_.mqtt;
  this->broker_ca_ = mqtt.ca;
  s_mqtt_tls = mqtt.tls;
  s_mqtt_ca = this->broker_ca_.c_str();
  client->set_broker_address(mqtt.host);
  client->set_broker_port(mqtt.port);
  client->set_username(mqtt.username);
  client->set_password(mqtt.password);
  client->set_client_id(this->identity_.id);
  client->set_topic_prefix(this->identity_.topic);
  const std::string status = this->identity_.topic + "/status";
  client->set_birth_message({status, "online", 1, true});
  client->set_last_will({status, "offline", 1, true});
  client->set_shutdown_message({status, "offline", 1, true});
  client->set_enable_on_boot(true);
  client->subscribe(
      this->identity_.topic + "/set",
      [this](StringRef topic, StringRef payload) { this->terminal_->on_set(payload.c_str(), payload.size()); }, 1);
  client->subscribe(
      this->identity_.topic + "/get",
      [this](StringRef topic, StringRef payload) { this->terminal_->on_get(payload.c_str(), payload.size()); }, 1);
}

void DoorTerminal::setup_keypad_() {
  for (auto *pin : this->row_pins_) {
    pin->digital_write(false);  // stays so: a row is either LOW or an input, never HIGH
    pin->setup();
    pin->pin_mode(gpio::FLAG_INPUT | gpio::FLAG_PULLUP);
  }
  for (auto *pin : this->column_pins_)
    pin->setup();
}

// Never log the keys here, they are the codes.
void DoorTerminal::scan_keypad_() {
  const uint64_t now = millis_64();
  if (now < this->next_scan_)
    return;
  this->next_scan_ = now + SCAN_INTERVAL_MS;
  uint32_t closed = 0, key = 1;
  for (auto *row : this->row_pins_) {
    row->pin_mode(gpio::FLAG_OUTPUT);
    delayMicroseconds(ROW_SETTLE_US);
    for (auto *column : this->column_pins_) {
      if (!column->digital_read())
        closed |= key;
      key <<= 1;
    }
    row->pin_mode(gpio::FLAG_INPUT | gpio::FLAG_PULLUP);
  }
  const int pressed = this->key_scanner_.update(now, closed);
  if (pressed != doorcore::KeyScanner::NONE)
    this->terminal_->key(this->keypad_keys_[pressed]);
}

void DoorTerminal::check_button_() {
  const uint64_t now = millis_64();
  const auto action = this->button_.update(now, this->button_pin_->digital_read());
  if (action == doorcore::HoldButton::Action::HOTSPOT) {
    if (this->provisioning_.request_hotspot())
      this->restart_soon_();
  } else if (action == doorcore::HoldButton::Action::FACTORY_RESET) {
    this->erase_ = true;
    this->restart_soon_();
  }
  if (this->led_pin_ != nullptr) {
    this->led_pin_->digital_write(doorcore::board_led(
        {this->button_.pending(), this->restart_at_ != 0, this->provisioning_.hotspot(), this->wifi_connected_}, now));
  }
}

void DoorTerminal::factory_reset_() {
  ESP_LOGW(TAG, "Factory reset");
  this->latch(false, 0);
  // Everything else goes last: if the power fails, the terminal is still set up and the reset can be repeated.
  for (size_t at = 0; at < this->log_partition_.size(); at += doorcore::FlashRegion::SECTOR) {
    this->log_partition_.erase_sector(at);
    App.feed_wdt();
  }
  global_preferences->reset();  // all of NVS, codes and passwords included
}

void DoorTerminal::loop() {
  doorcore::Clock clock;
  const ESPTime now = this->time_->now();
  if (now.is_valid()) {
    clock.valid = true;
    clock.utc = static_cast<uint32_t>(now.timestamp);
    clock.local_minutes = now.hour * 60 + now.minute;
  }
  const bool connected = mqtt::global_mqtt_client->is_connected();
  if (connected != this->connected_) {
    this->connected_ = connected;
    this->outbox_.clear();  // everything that matters is published again after connecting
    if (connected) {
      this->terminal_->on_connect();
    } else {
      this->terminal_->on_disconnect();
    }
  }
  this->terminal_->loop(millis_64(), clock);
  this->scan_keypad_();
  this->check_button_();

  const bool wifi_connected = wifi::global_wifi_component->is_connected();
  if (wifi_connected && !this->wifi_connected_) {
    for (const auto &address : wifi::global_wifi_component->wifi_sta_ip_addresses()) {
      char text[network::IP_ADDRESS_BUFFER_SIZE];
      if (address.is_set() && address.is_ip4())  // the list has empty places
        ESP_LOGI(TAG, "Page at https://%s.local or https://%s", this->network_name_.c_str(), address.str_to(text));
    }
  }
  this->wifi_connected_ = wifi_connected;
  // Until then the bootloader returns to the previous firmware at the next start.
  if (!this->firmware_confirmed_ && (millis_64() >= CONFIRM_FIRMWARE_MS || this->restart_at_ != 0)) {
    this->firmware_confirmed_ = true;
    esp_ota_mark_app_valid_cancel_rollback();
  }
  if (this->restart_at_ == 0 && !this->web_->uploading() && this->provisioning_.loop(millis_64(), wifi_connected))
    this->restart_soon_();
  if (this->restart_at_ != 0 && millis_64() >= this->restart_at_ && !this->terminal_->latch_active()) {
    if (this->erase_)
      this->factory_reset_();
    App.safe_reboot();
  }

  while (!this->outbox_.empty()) {
    const Outgoing &next = this->outbox_.front();
    if (!mqtt::global_mqtt_client->publish(next.topic, next.payload, next.qos, next.retain))
      break;
    this->outbox_.pop_front();
  }
}

void DoorTerminal::on_shutdown() { this->latch(false, 0); }

void DoorTerminal::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Door terminal:\n"
                "  Topic: %s\n"
                "  Keys: %s\n"
                "  Log partition: %u KB\n"
                "  Set up: %s, MQTT: %s, relay: %s",
                this->identity_.topic.c_str(), this->caps_.keys.c_str(),
                static_cast<unsigned>(this->log_partition_.size() / 1024), YESNO(this->config_.configured()),
                !this->config_.mqtt.enabled() ? "off" : this->config_.mqtt.tls ? "TLS" : "not encrypted",
                !this->latch_ready_                                      ? "unknown, latch off"
                : this->config_.relay == doorcore::Relay::ACTIVE_LOW ? "switches on LOW"
                                                                         : "switches on HIGH");
  LOG_PIN("  Latch pin: ", this->latch_pin_);
  for (auto *pin : this->row_pins_)
    LOG_PIN("  Keypad row: ", pin);
  for (auto *pin : this->column_pins_)
    LOG_PIN("  Keypad column: ", pin);
}

// ---- Host

bool DoorTerminal::publish(const std::string &suffix, const std::string &payload, uint8_t qos, bool retain) {
  return this->send_({this->identity_.topic + suffix, payload, qos, retain});
}

bool DoorTerminal::publish_absolute(const std::string &topic, const std::string &payload, bool retain) {
  return this->send_({topic, payload, 1, retain});
}

bool DoorTerminal::send_(Outgoing &&message) {
  if (!this->connected_ || this->outbox_.size() >= OUTBOX_LIMIT)
    return false;
  this->outbox_.push_back(std::move(message));
  return true;
}

void DoorTerminal::latch(bool on, uint32_t max_ms) {
  if (this->latch_timer_ == nullptr || !this->latch_ready_)
    return;
  esp_timer_stop(this->latch_timer_);  // fails harmlessly if it is not running
  // No timer, no opening: the latch must never be on without its safety cut-off.
  if (on && esp_timer_start_once(this->latch_timer_, max_ms * 1000ULL) != ESP_OK)
    on = false;
  this->latch_pin_->digital_write(on);
}

void DoorTerminal::backlight(uint8_t percent) {
  if (this->backlight_ != nullptr)
    this->backlight_->set_level(percent / 100.0f);
}

void DoorTerminal::describe(JsonObject out) {
  auto *wifi = wifi::global_wifi_component;
  out["default_name"] = this->default_name_;
  out["display_name"] = this->identity_.name;
  out["firmware"] = this->identity_.firmware;
  if (const auto *slot = esp_ota_get_next_update_partition(nullptr))
    out["firmware_max"] = slot->size;
  out["uptime"] = static_cast<uint32_t>(millis_64() / 1000);
  out["free_memory"] = esp_get_minimum_free_heap_size();
  out["mqtt_connected"] = this->connected_;
  out["pins"] = serialized(this->pins_);
  if (!this->provisioning_.hotspot()) {
    out["rssi"] = wifi->wifi_rssi();
    for (const auto &address : wifi->wifi_sta_ip_addresses()) {
      char text[network::IP_ADDRESS_BUFFER_SIZE];
      if (address.is_set() && address.is_ip4())  // the list has empty places
        out["ip"] = std::string(address.str_to(text));
    }
    return;
  }
  JsonArray networks = out["networks"].to<JsonArray>();
  for (const auto &result : wifi->get_scan_result()) {
    if (networks.size() < 20 && !result.get_ssid().empty())
      networks.add<JsonObject>()["ssid"] = std::string(result.get_ssid().c_str());
  }
}

}  // namespace esphome::door_terminal

extern "C" {
esp_mqtt_client_handle_t __real_esp_mqtt_client_init(const esp_mqtt_client_config_t *config);
// Replaces the original through a linker option in __init__.py.
esp_mqtt_client_handle_t __wrap_esp_mqtt_client_init(const esp_mqtt_client_config_t *config) {
  esp_mqtt_client_config_t changed = *config;
  changed.broker.verification.crt_bundle_attach = nullptr;  // trust only the certificate from the page
  if (esphome::door_terminal::s_mqtt_tls) {
    changed.broker.address.transport = MQTT_TRANSPORT_OVER_SSL;
    changed.broker.verification.certificate = esphome::door_terminal::s_mqtt_ca;
  } else {
    changed.broker.address.transport = MQTT_TRANSPORT_OVER_TCP;
  }
  return __real_esp_mqtt_client_init(&changed);
}
}
