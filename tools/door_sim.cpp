// The real terminal core as a PC program. tools/fake_terminal.py connects it to MQTT.
//
// Usage: door_sim <state dir> <id> <name> <keys> <enter key: 0|1> [web]
// With "web" it is set up through the web page like a real terminal, and MQTT is off until it is configured there.
// Input lines:  K<keys>  S<json> (…/set)  G<json> (…/get)  C (connected)  D (disconnected)
//               W<number> <method> <path> <json> (request of the page), separated by tabs; H (hotspot at the next start)
//               A<ms> (skip time ahead)  U<epoch> (set clock, 0 = unknown)
// Output lines: M <broker or -> <port> <hotspot: 0|1> <page password> <topic> (once, with "web")
//               R <number> <status> <then: 0|1 restart|2 factory reset> <json>
//               P <topic> <retain> <payload>  L <0|1> (latch)  B <percent> (backlight), separated by tabs
#include "../tests/core/fakes.h"
#include "core_web.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <poll.h>
#include <random>
#include <unistd.h>

namespace fs = std::filesystem;

struct FileKv : doorcore::KvStorage {
  fs::path dir;
  explicit FileKv(fs::path d) : dir(std::move(d)) {}
  size_t load(const char *key, void *out, size_t max_len) override {
    std::ifstream in(dir / key, std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(in)), {});
    if (!in.is_open() || data.size() > max_len)
      return 0;
    memcpy(out, data.data(), data.size());
    return data.size();
  }
  bool save(const char *key, const void *data, size_t len) override {
    std::ofstream(dir / key, std::ios::binary).write(static_cast<const char *>(data), len);
    return true;
  }
  bool erase(const char *key) override {
    fs::remove(dir / key);
    return true;
  }
};

struct FileFlash : FakeFlash {
  fs::path path;
  FileFlash(fs::path p, size_t sectors) : FakeFlash(sectors), path(std::move(p)) {
    std::ifstream in(path, std::ios::binary);
    if (in)
      in.read(reinterpret_cast<char *>(mem.data()), mem.size());
  }
  void store() { std::ofstream(path, std::ios::binary).write(reinterpret_cast<char *>(mem.data()), mem.size()); }
  bool write(size_t offset, const void *data, size_t len) override {
    const bool ok = FakeFlash::write(offset, data, len);
    store();
    return ok;
  }
};

struct StdoutHost : doorcore::Host {
  std::string topic;
  std::random_device rng;
  bool publish(const std::string &suffix, const std::string &payload, uint8_t, bool retain) override {
    return publish_absolute(topic + suffix, payload, retain);
  }
  bool publish_absolute(const std::string &full, const std::string &payload, bool retain) override {
    std::cout << "P\t" << full << '\t' << retain << '\t' << payload << std::endl;
    return true;
  }
  void latch(bool on, uint32_t) override { std::cout << "L\t" << on << std::endl; }
  void backlight(uint8_t percent) override { std::cout << "B\t" << int(percent) << std::endl; }
  uint32_t random() override { return rng(); }
};

struct SimWebHost : doorcore::WebHost {
  std::chrono::steady_clock::time_point start{std::chrono::steady_clock::now()};
  bool hotspot{false}, connected{false};
  std::string name;
  void describe(JsonObject out) override {
    out["default_name"] = "door-terminal-abc123";
    out["display_name"] = name;
    out["ip"] = hotspot ? "192.168.4.1" : "192.0.2.20";
    out["firmware"] = "sim";
    out["firmware_max"] = 1703936;
    out["uptime"] = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
    out["mqtt_connected"] = connected;
    if (hotspot) {
      for (const char *ssid : {"Home", "<img src=x onerror=alert(1)>"})
        out["networks"].add<JsonObject>()["ssid"] = ssid;
    } else {
      out["rssi"] = -61;
    }
    JsonObject pins = out["pins"].to<JsonObject>();
    auto pin = [](JsonObject o, int gpio, const char *label, const char *keys = nullptr) {
      o["gpio"] = gpio;
      o["label"] = label;
      if (keys != nullptr)
        o["keys"] = keys;
    };
    JsonArray rows = pins["rows"].to<JsonArray>(), columns = pins["columns"].to<JsonArray>();
    pin(rows.add<JsonObject>(), 16, "RX2", "123");
    pin(rows.add<JsonObject>(), 17, "TX2", "456");
    pin(rows.add<JsonObject>(), 18, "D18", "789");
    pin(rows.add<JsonObject>(), 19, "D19", "*0#");
    pin(columns.add<JsonObject>(), 21, "D21", "147*");
    pin(columns.add<JsonObject>(), 22, "D22", "2580");
    pin(columns.add<JsonObject>(), 23, "D23", "369#");
    pin(pins["latch"].to<JsonObject>(), 26, "D26");
    pin(pins["backlight"].to<JsonObject>(), 27, "D27");
  }
};

int main(int argc, char **argv) {
  const bool web = argc == 7 && std::string(argv[6]) == "web";
  if (argc != 6 && !web) {
    std::cerr << "usage: door_sim <state dir> <id> <name> <keys> <enter key: 0|1> [web]\n";
    return 2;
  }
  const fs::path dir = argv[1];
  fs::create_directories(dir / "kv");
  FileKv kv(dir / "kv");
  FileFlash flash(dir / "log.bin", 4);
  doorcore::Capabilities caps;
  caps.keys = argv[4];
  caps.guest_keys = caps.keys;
  caps.enter_key = argv[5][0] == '1';
  doorcore::Identity identity;
  doorcore::Config config;
  doorcore::Provisioning provisioning(kv);
  SimWebHost web_host;
  identity.id = argv[2];
  identity.name = argv[3];
  if (web) {
    config.load(kv);
    provisioning.begin(config, 0);
    web_host.hotspot = provisioning.hotspot();
    web_host.name = doorcore::display_name(config, config.name.empty() ? identity.id : config.name);
    if (!config.name.empty()) {
      identity.id = doorcore::device_id(config, config.name);
      identity.name = doorcore::display_name(config, config.name);
    }
  }
  identity.model = "Simulated terminal";
  identity.firmware = "sim";
  identity.topic = "smartlock/" + identity.id;
  StdoutHost host;
  host.topic = identity.topic;
  doorcore::Terminal terminal(host, kv, flash, caps, identity);

  uint64_t skipped = 0;
  int64_t clock_shift = 0;
  bool clock_valid = true;
  auto now_ms = [&] {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count()) + skipped;
  };
  auto tick = [&] {
    doorcore::Clock clock;
    const time_t utc = time(nullptr) + clock_shift + skipped / 1000;
    tm local{};
    localtime_r(&utc, &local);
    clock.valid = clock_valid;
    clock.utc = uint32_t(utc);
    clock.local_minutes = uint16_t(local.tm_hour * 60 + local.tm_min);
    terminal.loop(now_ms(), clock);
  };
  terminal.setup(now_ms());
  if (web) {
    if (config.clear_codes && terminal.clear_codes()) {
      config.clear_codes = false;
      config.save(kv);
    }
    terminal.set_latch_enabled(config.relay != doorcore::Relay::UNKNOWN);
    std::cout << "M\t" << (config.mqtt.enabled() ? config.mqtt.host : "-") << '\t' << config.mqtt.port << '\t'
              << provisioning.hotspot() << '\t' << config.password << '\t' << identity.topic << std::endl;
  }
  doorcore::WebApi api(web_host, kv, terminal, config, provisioning, provisioning.hotspot());

  std::string buffer;
  char chunk[4096];
  while (true) {
    pollfd fd{STDIN_FILENO, POLLIN, 0};
    if (poll(&fd, 1, 20) > 0) {
      const ssize_t n = read(STDIN_FILENO, chunk, sizeof(chunk));
      if (n <= 0)
        return 0;
      buffer.append(chunk, n);
    }
    tick();
    size_t end;
    while ((end = buffer.find('\n')) != std::string::npos) {
      const std::string line = buffer.substr(0, end);
      buffer.erase(0, end + 1);
      if (line.empty())
        continue;
      const std::string arg = line.substr(1);
      switch (line[0]) {
        case 'K':
          for (char key : arg)
            terminal.key(key);
          break;
        case 'S': terminal.on_set(arg.data(), arg.size()); break;
        case 'G': terminal.on_get(arg.data(), arg.size()); break;
        case 'C':
          web_host.connected = true;
          terminal.on_connect();
          break;
        case 'D':
          web_host.connected = false;
          terminal.on_disconnect();
          break;
        case 'H': provisioning.request_hotspot(); break;
        case 'W': {
          std::string part[4];
          size_t at = 0;
          for (int i = 0; i < 4; i++) {
            const size_t tab = i == 3 ? std::string::npos : arg.find('\t', at);
            part[i] = arg.substr(at, tab == std::string::npos ? tab : tab - at);
            at = tab == std::string::npos ? arg.size() : tab + 1;
          }
          const auto answer = api.handle(part[1], part[2], part[3]);
          std::cout << "R\t" << part[0] << '\t' << answer.status << '\t' << int(answer.then) << '\t' << answer.body << std::endl;
          break;
        }
        case 'A': skipped += std::stoull(arg); break;
        case 'U':
          clock_valid = arg != "0";
          clock_shift = clock_valid ? std::stoll(arg) - time(nullptr) - int64_t(skipped / 1000) : 0;
          break;
      }
      tick();
    }
  }
}
