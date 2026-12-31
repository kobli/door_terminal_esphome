#pragma once
// In-memory stand-ins for flash, NVS and the outside world.

#include "core_terminal.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

struct FakeKv : doorcore::KvStorage {
  std::map<std::string, std::string> data;
  bool broken{false};
  int writes_left{-1};  // >= 0: the power fails after this many writes
  bool fails() { return broken || writes_left == 0 || (writes_left > 0 && writes_left-- == 0); }
  size_t load(const char *key, void *out, size_t max_len) override {
    auto it = data.find(key);
    if (it == data.end() || it->second.size() > max_len)
      return 0;
    memcpy(out, it->second.data(), it->second.size());
    return it->second.size();
  }
  bool save(const char *key, const void *in, size_t len) override {
    if (fails())
      return false;
    data[key].assign(static_cast<const char *>(in), len);
    return true;
  }
  bool erase(const char *key) override {
    if (fails())
      return false;
    data.erase(key);
    return true;
  }
};

struct FakeFlash : doorcore::FlashRegion {
  std::vector<uint8_t> mem;
  int torn_bytes{-1};  // >= 0: the next write stops after this many bytes, like a power cut
  size_t erases{0};
  explicit FakeFlash(size_t sectors) : mem(sectors * SECTOR, 0xFF) {}
  size_t size() const override { return mem.size(); }
  bool read(size_t offset, void *out, size_t len) override {
    memcpy(out, &mem.at(offset), len);
    return true;
  }
  bool write(size_t offset, const void *in, size_t len) override {
    const auto *bytes = static_cast<const uint8_t *>(in);
    const size_t n = torn_bytes >= 0 ? torn_bytes : len;
    for (size_t i = 0; i < n; i++)
      mem.at(offset + i) &= bytes[i];  // NOR flash can only clear bits
    const bool ok = torn_bytes < 0;
    torn_bytes = -1;
    return ok;
  }
  bool erase_sector(size_t offset) override {
    memset(&mem.at(offset), 0xFF, SECTOR);
    erases++;
    return true;
  }
};

struct Message {
  std::string topic, payload;
  bool retain;
};

struct FakeHost : doorcore::Host {
  std::vector<Message> sent;
  bool latch_on{false};
  uint32_t latch_max{0};
  int latch_count{0};
  int light{-1};
  uint32_t seed{1000};
  bool publish(const std::string &suffix, const std::string &payload, uint8_t, bool retain) override {
    sent.push_back({suffix, payload, retain});
    return true;
  }
  bool publish_absolute(const std::string &topic, const std::string &payload, bool retain) override {
    sent.push_back({topic, payload, retain});
    return true;
  }
  void latch(bool on, uint32_t max_ms) override {
    latch_on = on;
    latch_max = max_ms;
    latch_count += on;
  }
  void backlight(uint8_t percent) override { light = percent; }
  uint32_t random() override { return ++seed; }
};
