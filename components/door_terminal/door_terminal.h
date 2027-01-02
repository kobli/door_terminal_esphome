#pragma once
// ESPHome adapter: connects the terminal core to the keypad, outputs, clock, flash, Wi-Fi and MQTT.

#include "core_button.h"
#include "core_config.h"
#include "core_keypad.h"
#include "core_terminal.h"
#include "door_web.h"

#include "esphome/components/mqtt/mqtt_client.h"
#include "esphome/components/output/float_output.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/component.h"
#include "esphome/core/gpio.h"

#include <deque>
#include <esp_partition.h>
#include <esp_timer.h>
#include <memory>
#include <nvs.h>
#include <vector>

namespace esphome::door_terminal {

class NvsStorage final : public doorcore::KvStorage {
 public:
  bool open();
  size_t load(const char *key, void *data, size_t max_len) override;
  bool save(const char *key, const void *data, size_t len) override;
  bool erase(const char *key) override;

 private:
  nvs_handle_t handle_{0};
};

class LogPartition final : public doorcore::FlashRegion {
 public:
  bool open();
  size_t size() const override { return this->partition_ == nullptr ? 0 : this->partition_->size; }
  bool read(size_t offset, void *data, size_t len) override;
  bool write(size_t offset, const void *data, size_t len) override;
  bool erase_sector(size_t offset) override;

 private:
  const esp_partition_t *partition_{nullptr};
};

class DoorTerminal final : public Component, public doorcore::Host, public doorcore::WebHost {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void on_shutdown() override;

  void add_keypad_row(InternalGPIOPin *pin) { this->row_pins_.push_back(pin); }
  void add_keypad_column(InternalGPIOPin *pin) { this->column_pins_.push_back(pin); }
  void set_keypad_keys(const char *keys) { this->keypad_keys_ = keys; }
  void set_keypad_debounce(uint32_t ms) { this->key_scanner_.set_debounce(ms); }
  void set_time(time::RealTimeClock *time) { this->time_ = time; }
  void set_latch_pin(InternalGPIOPin *pin) { this->latch_pin_ = pin; }
  void set_button_pin(InternalGPIOPin *pin) { this->button_pin_ = pin; }
  void set_led_pin(InternalGPIOPin *pin) { this->led_pin_ = pin; }
  void set_web(DoorWeb *web) { this->web_ = web; }
  void set_pins(const char *json) { this->pins_ = json; }
  void set_hotspot_password(const char *password) { this->hotspot_password_ = password; }
  void set_backlight(output::FloatOutput *backlight) { this->backlight_ = backlight; }
  void set_keys(const std::string &keys) { this->caps_.keys = keys; }
  void set_guest_keys(const std::string &keys) { this->caps_.guest_keys = keys; }
  void set_enter_key(bool enter_key) { this->caps_.enter_key = enter_key; }

 private:
  struct Outgoing {
    std::string topic, payload;
    uint8_t qos;
    bool retain;
  };

  bool publish(const std::string &suffix, const std::string &payload, uint8_t qos, bool retain) override;
  bool publish_absolute(const std::string &topic, const std::string &payload, bool retain) override;
  void latch(bool on, uint32_t max_ms) override;
  void backlight(uint8_t percent) override;
  uint32_t random() override { return random_uint32(); }
  void describe(JsonObject out) override;

  void start_network_();
  void start_mqtt_();
  void setup_keypad_();
  void scan_keypad_();
  void check_button_();
  void restart_soon_() { this->restart_at_ = millis_64() + 1500; }  // time for the answer to get out
  void factory_reset_();

  bool send_(Outgoing &&message);

  std::vector<InternalGPIOPin *> row_pins_, column_pins_;
  const char *keypad_keys_{""};  // row by row
  doorcore::KeyScanner key_scanner_;
  uint64_t next_scan_{0};
  time::RealTimeClock *time_{nullptr};
  InternalGPIOPin *latch_pin_{nullptr};
  InternalGPIOPin *button_pin_{nullptr};
  InternalGPIOPin *led_pin_{nullptr};
  DoorWeb *web_{nullptr};
  const char *pins_{"{}"};
  const char *hotspot_password_{""};
  output::FloatOutput *backlight_{nullptr};
  doorcore::Capabilities caps_;
  doorcore::Identity identity_;

  NvsStorage nvs_;
  LogPartition log_partition_;
  doorcore::Config config_;
  doorcore::Provisioning provisioning_{nvs_};
  doorcore::HoldButton button_;
  std::unique_ptr<doorcore::Terminal> terminal_;
  std::unique_ptr<doorcore::WebApi> api_;
  std::string default_name_, network_name_, broker_ca_;
  bool latch_ready_{false};
  bool wifi_connected_{false};
  bool firmware_confirmed_{false};
  bool erase_{false};
  uint64_t restart_at_{0};
  esp_timer_handle_t latch_timer_{nullptr};
  std::deque<Outgoing> outbox_;
  bool connected_{false};
};

}  // namespace esphome::door_terminal
