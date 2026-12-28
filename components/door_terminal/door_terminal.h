#pragma once
// ESPHome adapter: connects the terminal core to the keypad, outputs, clock, flash and MQTT.

#include "core_terminal.h"

#include "esphome/components/key_provider/key_provider.h"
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

class DoorTerminal final : public Component, public doorcore::Host {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void on_shutdown() override;

  void set_keypad(key_provider::KeyProvider *keypad) { this->keypad_ = keypad; }
  void set_time(time::RealTimeClock *time) { this->time_ = time; }
  void set_latch_pin(InternalGPIOPin *pin) { this->latch_pin_ = pin; }
  void set_backlight(output::FloatOutput *backlight) { this->backlight_ = backlight; }
  void set_keys(const std::string &keys) { this->caps_.keys = keys; }
  void set_guest_keys(const std::string &keys) { this->caps_.guest_keys = keys; }
  void set_enter_key(bool enter_key) { this->caps_.enter_key = enter_key; }
  void set_identity(const std::string &id, const std::string &name) {
    this->identity_.id = id;
    this->identity_.name = name;
  }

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

  bool send_(Outgoing &&message);

  key_provider::KeyProvider *keypad_{nullptr};
  time::RealTimeClock *time_{nullptr};
  InternalGPIOPin *latch_pin_{nullptr};
  output::FloatOutput *backlight_{nullptr};
  doorcore::Capabilities caps_;
  doorcore::Identity identity_;

  NvsStorage nvs_;
  LogPartition log_partition_;
  std::unique_ptr<doorcore::Terminal> terminal_;
  esp_timer_handle_t latch_timer_{nullptr};
  std::deque<Outgoing> outbox_;
  bool connected_{false};
};

}  // namespace esphome::door_terminal
