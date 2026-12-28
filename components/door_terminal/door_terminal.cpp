#include "door_terminal.h"

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/version.h"

namespace esphome::door_terminal {

static const char *const TAG = "door_terminal";
static constexpr size_t OUTBOX_LIMIT = 40;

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
  this->latch_pin_->setup();
  this->latch_pin_->digital_write(false);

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

  char mac[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  this->identity_.mac = get_mac_address_pretty_into_buffer(mac);
  this->identity_.firmware = "ESPHome " ESPHOME_VERSION;
  this->identity_.topic = mqtt::global_mqtt_client->get_topic_prefix();
  this->identity_.discovery_prefix = mqtt::global_mqtt_client->get_discovery_info().prefix;

  this->terminal_ =
      std::make_unique<doorcore::Terminal>(*this, this->nvs_, this->log_partition_, this->caps_, this->identity_);
  this->terminal_->setup(millis_64());

  this->keypad_->add_on_key_callback([this](uint8_t key) { this->terminal_->key(static_cast<char>(key)); });
  mqtt::global_mqtt_client->subscribe(
      this->identity_.topic + "/set",
      [this](StringRef topic, StringRef payload) { this->terminal_->on_set(payload.c_str(), payload.size()); }, 1);
  mqtt::global_mqtt_client->subscribe(
      this->identity_.topic + "/get",
      [this](StringRef topic, StringRef payload) { this->terminal_->on_get(payload.c_str(), payload.size()); }, 1);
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
                "  Log partition: %u KB",
                this->identity_.topic.c_str(), this->caps_.keys.c_str(),
                static_cast<unsigned>(this->log_partition_.size() / 1024));
  LOG_PIN("  Latch pin: ", this->latch_pin_);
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
  if (this->latch_timer_ == nullptr)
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

}  // namespace esphome::door_terminal
