// The real terminal core as a PC program. tools/fake_terminal.py connects it to MQTT.
//
// Usage: door_sim <state dir> <id> <name> <keys> <enter key: 0|1>
// Input lines:  K<keys>  S<json> (…/set)  G<json> (…/get)  C (connected)  D (disconnected)
//               A<ms> (skip time ahead)  U<epoch> (set clock, 0 = unknown)
// Output lines: P <topic> <retain> <payload>  L <0|1> (latch)  B <percent> (backlight), separated by tabs
#include "../tests/core/fakes.h"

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

int main(int argc, char **argv) {
  if (argc != 6) {
    std::cerr << "usage: door_sim <state dir> <id> <name> <keys> <enter key: 0|1>\n";
    return 2;
  }
  const fs::path dir = argv[1];
  fs::create_directories(dir / "kv");
  FileKv kv(dir / "kv");
  FileFlash flash(dir / "log.bin", 4);
  doorcore::Capabilities caps;
  caps.keys = argv[4];
  caps.enter_key = argv[5][0] == '1';
  doorcore::Identity identity;
  identity.id = argv[2];
  identity.name = argv[3];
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
        case 'C': terminal.on_connect(); break;
        case 'D': terminal.on_disconnect(); break;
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
