#include "fakes.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>

using namespace doorcore;

static int failures = 0;
#define CHECK(cond) \
  do { \
    if (!(cond)) { \
      printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      failures++; \
    } \
  } while (0)

static constexpr uint32_t NOW = 1800000000;
static constexpr uint64_t MINUTE = 60000, HOUR = 60 * MINUTE;

struct Rig {
  FakeKv kv;
  FakeFlash flash{4};
  FakeHost host;
  Capabilities caps;
  std::unique_ptr<Terminal> t;
  uint64_t ms{1000};
  Clock clock{true, NOW, 12 * 60};

  explicit Rig(Capabilities c = {}) : caps(std::move(c)) { boot(); }
  void boot() {
    Identity id;
    id.id = "front";
    id.name = "Front door";
    id.topic = "smartlock/front";
    t = std::make_unique<Terminal>(host, kv, flash, caps, id);
    ms = 1000;
    t->setup(ms);
    run(0);
  }
  void run(uint64_t advance) {
    ms += advance;
    if (clock.valid)
      clock.utc += advance / 1000;
    t->loop(ms, clock);
  }
  void type(const std::string &keys) {
    for (char k : keys)
      t->key(k);
    run(1);
  }
  // Types a code and reports whether the door opened; closes it again.
  bool opens(const std::string &keys) {
    const int before = host.latch_count;
    type(keys);
    const bool opened = host.latch_count > before;
    if (opened)
      run(31000);
    return opened;
  }
  std::string last(const std::string &topic) {
    for (auto it = host.sent.rbegin(); it != host.sent.rend(); ++it) {
      if (it->topic == topic)
        return it->payload;
    }
    return "";
  }
  // Sends a command, returns the error ("" = ok, "none" = no answer).
  std::string set(const std::string &json) {
    host.sent.clear();
    t->on_set(json.data(), json.size());
    JsonDocument doc;
    if (deserializeJson(doc, last("/result")))
      return "none";
    return doc["ok"].as<bool>() ? "" : doc["error"].as<std::string>();
  }
  std::string add(int id, const std::string &pin, const std::string &extra = "") {
    return set("{\"pin_code\":{\"user\":" + std::to_string(id) + ",\"pin_code\":\"" + pin + "\",\"name\":\"N" +
               std::to_string(id) + "\"" + (extra.empty() ? "" : "," + extra) + "}}");
  }
  void connect() {
    t->on_connect();
    run(5000);
  }
  std::vector<std::string> events() {
    LogStore log(flash);
    log.begin();
    std::vector<std::string> out;
    for (const auto &r : log.read(1, 10000))
      out.push_back(event_name(r.event));
    return out;
  }
};

static void test_accept_and_reject() {
  Rig r;
  r.connect();
  CHECK(r.add(1, "123456") == "");
  CHECK(r.add(2, "12341") == "");
  CHECK(r.opens("123456#"));
  CHECK(r.opens("12341#"));
  CHECK(!r.opens("123457#"));
  CHECK(!r.opens("#"));
  CHECK(!r.opens("12345"));    // not submitted
  CHECK(r.opens("*123456#"));  // cleared, then correct
  CHECK(!r.opens("0123456#"));
  CHECK(!r.opens("1234567890123456#"));  // longer than any code
  r.type("123");
  r.run(10001);  // entry times out
  CHECK(!r.opens("456#"));
  CHECK(r.opens("123456#"));
}

static void test_code_rules() {
  Rig r;
  r.connect();
  CHECK(r.add(1, "12345") == "bad_length");  // 5 is not a guest key, so this is a short resident code
  CHECK(r.add(1, "12345a") == "key_not_available");
  CHECK(r.add(1, "123456", "\"type\":\"guest\"") == "not_a_guest_code");
  CHECK(r.add(1, "123456", "\"valid_from\":200,\"valid_until\":100") == "bad_validity");
  CHECK(r.add(1, "123456", "\"mode\":\"create\"") == "");
  CHECK(r.add(1, "654321", "\"mode\":\"create\"") == "id_in_use");
  CHECK(r.add(1, "123456", "\"mode\":\"create\"") == "");  // repeated command
  CHECK(r.opens("123456#"));  // the refused command changed nothing
  CHECK(r.add(2, "123456") == "duplicate_pin");
  CHECK(r.add(1, "654321", "\"mode\":\"replace\"") == "");
  CHECK(!r.opens("123456#"));
  CHECK(r.opens("654321#"));
  CHECK(r.set("{\"pin_code\":{\"user\":1,\"user_enabled\":false,\"pin_code\":null}}") == "");
  CHECK(r.set("{\"pin_code\":{\"user\":1,\"user_enabled\":false,\"pin_code\":null}}") == "");  // repeatable
  CHECK(!r.opens("654321#"));
  for (int i = 1; i <= 50; i++)
    CHECK(r.add(i * 1000, std::to_string(700000 + i)) == "");
  CHECK(r.add(7, "999999") == "full");
  CHECK(r.add(5000, "999999") == "");  // replacing still works
}

static void test_validity() {
  Rig r;
  r.connect();
  r.add(1, "123456", "\"valid_from\":" + std::to_string(NOW + 100) + ",\"valid_until\":" + std::to_string(NOW + 200));
  auto at = [&](uint32_t utc) {
    r.clock.utc = utc;
    r.run(0);
    return r.opens("123456#");
  };
  CHECK(!at(NOW + 99));
  CHECK(at(NOW + 100));
  CHECK(at(NOW + 199));
  CHECK(!at(NOW + 200));
  r.clock.valid = false;
  r.run(0);
  CHECK(!r.opens("123456#"));
  r.add(2, "222222");
  CHECK(r.opens("222222#"));  // permanent codes work without a clock
  const auto events = r.events();
  auto has = [&](const char *name) { return std::find(events.begin(), events.end(), name) != events.end(); };
  CHECK(has("not_yet_valid"));
  CHECK(has("expired"));
  CHECK(has("clock_unknown"));
}

static void test_max_uses() {
  Rig r;
  r.connect();
  r.add(1, "123456", "\"max_uses\":2");
  CHECK(r.opens("123456#"));
  r.boot();
  r.connect();
  CHECK(r.opens("123456#"));
  CHECK(!r.opens("123456#"));
  CHECK(r.add(1, "123456", "\"max_uses\":2,\"name\":\"renamed\"") == "");
  CHECK(!r.opens("123456#"));  // renaming does not refill it
  CHECK(r.add(1, "123457", "\"max_uses\":1") == "");
  r.kv.broken = true;
  CHECK(!r.opens("123457#"));  // the use can't be stored, so the door stays shut
}

static void test_lockout() {
  Rig r;
  r.connect();
  r.add(1, "123456");
  auto fail5 = [&] {
    for (int i = 0; i < 5; i++)
      CHECK(!r.opens("999999#"));
  };
  fail5();
  CHECK(r.t->locked_out());
  CHECK(!r.opens("123456#"));
  r.run(1000);  // the signal for the last wrong code is over
  const size_t sent = r.host.sent.size();
  for (char key : std::string("123456#*")) {
    r.t->key(key);
    CHECK(r.host.light == 0);  // the keypad does not react
  }
  CHECK(r.host.sent.size() == sent);
  r.run(MINUTE - 2000);
  CHECK(r.t->locked_out());
  r.t->key('9');  // not kept: one digit more would make the next entry wrong
  r.run(2000);
  CHECK(!r.t->locked_out());
  r.t->key('1');
  CHECK(r.host.light == 100);
  CHECK(r.opens("23456#"));
  fail5();
  r.run(MINUTE);
  CHECK(!r.t->locked_out());
  fail5();
  r.run(MINUTE);
  CHECK(r.t->locked_out());  // second lockout is longer
  r.boot();                  // cutting the power does not help
  CHECK(r.t->locked_out());
  r.run(2 * MINUTE);
  CHECK(!r.t->locked_out());
  CHECK(r.opens("123456#"));
  fail5();
  r.run(MINUTE);
  CHECK(!r.t->locked_out());  // success reset the duration

  r.connect();
  CHECK(r.set("{\"settings\":{\"lockout_enabled\":false}}") == "");
  for (int i = 0; i < 30; i++)
    r.opens("999999#");
  CHECK(!r.t->locked_out());
}

static void test_lockout_cap() {
  Rig r;
  for (int n = 0; n < 40; n++) {
    for (int i = 0; i < 5; i++)
      r.opens("999999#");
    CHECK(r.t->locked_out());
    r.run(5 * MINUTE);
    CHECK(!r.t->locked_out());
  }
}

static void test_guest_limit() {
  Rig r;
  r.connect();
  r.add(1, "123456");
  r.add(2, "12341");
  r.set("{\"settings\":{\"lockout_enabled\":false}}");
  for (int i = 0; i < 20; i++)
    r.opens("999999#");
  CHECK(!r.t->guest_paused());  // these can't be guest codes
  for (int i = 0; i < 10; i++) {
    CHECK(!r.t->guest_paused());
    r.opens("44444#");
    r.opens("123456#");  // a resident coming home does not reset the count
  }
  CHECK(r.t->guest_paused());
  CHECK(!r.opens("12341#"));
  CHECK(r.opens("123456#"));
  r.boot();
  CHECK(r.t->guest_paused());
  r.run(23 * HOUR);
  CHECK(r.t->guest_paused());
  r.run(HOUR + 1);
  CHECK(!r.t->guest_paused());
  CHECK(r.opens("12341#"));

  for (int i = 0; i < 10; i++)
    r.opens("44444#");
  CHECK(r.t->guest_paused());
  r.connect();
  CHECK(r.set("{\"resume_guests\":true}") == "");
  CHECK(r.opens("12341#"));

  for (int i = 0; i < 30; i++) {  // slow guessing stays below the limit
    r.opens("44444#");
    r.run(3 * HOUR);
  }
  CHECK(!r.t->guest_paused());

  r.set("{\"settings\":{\"guest_length\":6}}");
  for (int i = 0; i < 10; i++)
    r.opens("44444#");
  CHECK(r.t->guest_paused());  // code 2 still has the old length, so guessing it still counts
}

static void test_no_enter_key() {
  Capabilities caps;
  caps.keys = "1234";
  caps.enter_key = false;
  Rig r(caps);
  r.connect();
  CHECK(r.add(1, "12341") == "");
  CHECK(r.add(2, "1234") == "bad_length");
  CHECK(r.add(2, "12345") == "key_not_available");
  CHECK(r.opens("12341"));
  CHECK(!r.opens("12342"));
}

static void test_unlatch() {
  Rig r;
  r.t->on_connect();
  r.add(1, "123456");
  CHECK(r.set("{\"state\":\"UNLOCK\"}") == "just_connected");
  CHECK(!r.host.latch_on);
  r.run(3000);
  CHECK(r.set("{\"state\":\"UNLOCK\"}") == "");
  CHECK(r.host.latch_on);
  CHECK(r.host.latch_max == 5000);
  r.run(4999);
  CHECK(r.host.latch_on);
  r.run(1);
  CHECK(!r.host.latch_on);
  CHECK(r.set("{\"settings\":{\"unlatch_seconds\":31}}") == "bad_value");
  CHECK(r.set("{\"settings\":{\"unlatch_seconds\":0}}") == "bad_value");
  CHECK(r.set("{\"settings\":{\"unlatch_seconds\":2}}") == "");
  r.boot();
  r.type("123456#");
  CHECK(r.host.latch_max == 2000);
  r.t->on_connect();
  r.run(1);
  CHECK(r.set("{\"state\":\"LOCK\"}") == "");
  CHECK(!r.host.latch_on);
  r.run(5000);
  r.set("{\"settings\":{\"remote_unlatch\":false}}");
  CHECK(r.set("{\"state\":\"UNLOCK\"}") == "remote_unlatch_disabled");
  CHECK(!r.host.latch_on);
}

static void test_backlight() {
  Rig r;
  r.connect();
  r.add(1, "123456");
  auto at = [&](int hour, int minute) {
    r.clock.local_minutes = hour * 60 + minute;
    r.run(1000);
    return r.host.light;
  };
  CHECK(at(19, 59) == 0);
  CHECK(at(20, 0) == 100);
  CHECK(at(23, 59) == 100);
  CHECK(at(0, 0) == 100);
  CHECK(at(6, 59) == 100);
  CHECK(at(7, 0) == 0);
  r.t->key('1');
  CHECK(r.host.light == 100);  // by day a key press lights up
  r.run(100);
  CHECK(r.host.light == 0);
  at(22, 0);
  r.t->key('1');
  CHECK(r.host.light == 0);  // by night it goes dark
  r.run(100);
  CHECK(r.host.light == 100);
  r.type("*123456#");
  r.run(900);
  CHECK(r.host.light == 0);
  r.run(200);
  CHECK(r.host.light == 100);
  CHECK(r.set("{\"settings\":{\"backlight_on\":\"08:30\",\"backlight_off\":\"09:00:00\",\"backlight_brightness\":40}}") == "");
  CHECK(at(8, 29) == 0);
  CHECK(at(8, 30) == 40);
  CHECK(at(9, 0) == 0);
  CHECK(r.set("{\"settings\":{\"backlight_on\":\"24:00\"}}") == "bad_value");
}

static void test_log_ring() {
  FakeFlash flash(4);  // 256 records, 192-256 kept
  LogStore log(flash);
  CHECK(log.begin());
  CHECK(log.oldest() == 0);
  for (uint32_t i = 1; i <= 1000; i++) {
    LogRecord r{};
    r.event = Event::INVALID;
    r.code_id = i;
    CHECK(log.append(r));
    CHECK(r.seq == i);
    if (i % 37 == 0) {  // reboot
      CHECK(log.begin());
      CHECK(log.newest() == i);
    }
    const auto all = log.read(1, 10000);
    CHECK(all.size() == i - log.oldest() + 1);
    CHECK(all.size() >= std::min<uint32_t>(i, 192));
    CHECK(all.front().seq == log.oldest() && all.back().seq == i && all.back().code_id == i);
  }
  const auto part = log.read(950, 20);
  CHECK(part.size() == 20 && part.front().seq == 950 && part.back().seq == 969);
  CHECK(log.read(1001, 20).empty());
}

static void test_log_power_cut() {
  for (int at = 0; at < 70; at++) {
    for (int bytes : {0, 1, 4, 30, 63}) {
      FakeFlash flash(3);
      LogStore log(flash);
      log.begin();
      LogRecord r{};
      r.event = Event::BOOT;
      for (int i = 0; i < at; i++)
        log.append(r);
      flash.torn_bytes = bytes;
      CHECK(!log.append(r));
      CHECK(log.begin());
      CHECK(log.newest() == static_cast<uint32_t>(at));
      CHECK(log.append(r) && log.append(r));
      log.begin();
      CHECK(log.read(1, 1000).size() == static_cast<size_t>(at) + 2);
    }
  }
}

static void test_log_delivery() {
  Rig r;
  r.add(1, "123456");
  for (int i = 0; i < 30; i++)
    r.opens("123456#");
  r.host.sent.clear();
  r.connect();
  auto batch = [&] {
    JsonDocument doc;
    deserializeJson(doc, r.last("/log"));
    return doc;
  };
  auto count = [&] {
    return std::count_if(r.host.sent.begin(), r.host.sent.end(), [](const Message &m) { return m.topic == "/log"; });
  };
  CHECK(count() == 1);
  CHECK(batch()["from"] == 1 && batch()["to"] == 20 && batch()["lost"] == 0);
  const uint32_t log_id = batch()["log_id"];
  r.run(29000);
  CHECK(count() == 1);
  r.run(2000);
  CHECK(count() == 2);  // not confirmed, so sent again
  const std::string resend = "{\"log\":{}}";
  r.t->on_get(resend.data(), resend.size());
  r.run(1);
  CHECK(count() == 3);  // sent again on request
  auto ack = [&](uint32_t seq, uint32_t id) {
    return r.set("{\"log_ack\":" + std::to_string(seq) + ",\"log_id\":" + std::to_string(id) + "}");
  };
  CHECK(ack(20, log_id + 1) == "wrong_log_id");
  CHECK(ack(5000, log_id) == "bad_value");
  CHECK(ack(20, log_id) == "");
  r.run(1);
  CHECK(batch()["from"] == 21 && batch()["to"] == 32);  // boot + code saved + 30 uses
  CHECK(ack(32, log_id) == "");
  r.host.sent.clear();
  r.boot();
  r.connect();
  CHECK(batch()["from"] == 33 && batch()["log_id"] == log_id);  // only the new boot record

  r.t->on_disconnect();
  for (int i = 0; i < 300; i++)
    r.opens("123456#");
  r.host.sent.clear();
  r.connect();
  const uint32_t from = batch()["from"], lost = batch()["lost"];
  CHECK(lost > 0 && from == 33 + lost);  // overwritten before download: the gap is reported

  r.host.sent.clear();
  const std::string again = "{\"log\":{\"from\":1}}";
  r.t->on_get(again.data(), again.size());
  r.run(1);
  CHECK(count() == 1);

  r.flash = FakeFlash(4);  // new flash chip or erased log
  r.host.sent.clear();
  r.boot();
  r.connect();
  CHECK(batch()["from"] == 1 && batch()["log_id"] != log_id);
}

static void test_no_digits_leak() {
  Rig r;
  r.connect();
  r.add(1, "314159", "\"max_uses\":3");
  r.host.sent.clear();
  r.opens("314159#");
  r.opens("271828#");
  r.connect();
  r.run(100000);
  for (const auto &m : r.host.sent) {
    CHECK(m.payload.find("314159") == std::string::npos);
    CHECK(m.payload.find("271828") == std::string::npos);
  }
  const std::string get = "{\"pin_code\":{\"user\":1}}";
  r.t->on_get(get.data(), get.size());
  CHECK(r.host.sent.back().payload.find("314159") != std::string::npos);  // only when asked
  CHECK(!r.host.sent.back().retain);
  const std::string raw(r.flash.mem.begin(), r.flash.mem.end());
  CHECK(raw.find("271828") == std::string::npos && raw.find("314159") == std::string::npos);
}

static void test_bad_input() {
  Rig r;
  r.connect();
  r.add(1, "123456");
  for (const char *json :
       {"", "x", "[]", "1", "null", "{", "{}", "{\"pin_code\":1}", "{\"pin_code\":{}}", "{\"pin_code\":{\"user\":-1}}",
        "{\"pin_code\":{\"user\":\"1\"}}", "{\"pin_code\":{\"user\":2}}", "{\"pin_code\":{\"user\":2,\"pin_code\":123456}}",
        "{\"pin_code\":{\"user\":2,\"pin_code\":\"\"}}", "{\"pin_code\":{\"user\":2,\"pin_code\":\"1234567890123\"}}",
        "{\"pin_code\":{\"user\":2,\"pin_code\":\"222222\",\"valid_until\":-5}}",
        "{\"pin_code\":{\"user\":2,\"pin_code\":\"222222\",\"valid_until\":\"tomorrow\"}}",
        "{\"pin_code\":{\"user\":2,\"pin_code\":\"222222\",\"max_uses\":70000}}",
        "{\"pin_code\":{\"user\":2,\"pin_code\":\"222222\",\"mode\":\"x\"}}",
        "{\"pin_code\":{\"user\":2,\"pin_code\":\"222222\",\"type\":\"x\"}}",
        "{\"pin_code\":{\"user\":2,\"pin_code\":\"222222\",\"name\":\"0123456789012345678901234567890123456789\"}}",
        "{\"settings\":{\"nope\":1}}", "{\"settings\":{\"unlatch_seconds\":\"5\"}}", "{\"settings\":{\"backlight_on\":5}}",
        "{\"settings\":{\"unlatch_seconds\":3,\"nope\":1}}", "{\"state\":\"OPEN\"}", "{\"log_ack\":-1}"}) {
    CHECK(r.set(json) != "");
    r.t->on_get(json, strlen(json));
  }
  CHECK(r.t->settings()[UNLATCH_SECONDS] == 5);  // settings change together or not at all
  CHECK(r.host.latch_count == 0);
  CHECK(r.opens("123456#"));
  CHECK(!r.opens("222222#"));
}

static void test_discovery() {
  Rig r;
  r.connect();
  JsonDocument doc;
  CHECK(!deserializeJson(doc, r.last("homeassistant/device/front/config")));
  CHECK(doc["device"]["identifiers"][0] == "zigbee2mqtt_front");
  CHECK(doc["components"]["lock"]["state_topic"] == "smartlock/front");
  CHECK(doc["components"].size() == 7 + SETTING_COUNT);
  CHECK(r.last("/set").empty());
}

int main() {
  const std::pair<const char *, std::function<void()>> tests[] = {
      {"accept and reject", test_accept_and_reject}, {"code rules", test_code_rules}, {"validity", test_validity},
      {"max uses", test_max_uses}, {"lockout", test_lockout}, {"lockout cap", test_lockout_cap},
      {"guest limit", test_guest_limit}, {"no enter key", test_no_enter_key}, {"unlatch", test_unlatch},
      {"backlight", test_backlight}, {"log ring", test_log_ring}, {"log power cut", test_log_power_cut},
      {"log delivery", test_log_delivery}, {"no digits leak", test_no_digits_leak}, {"bad input", test_bad_input},
      {"discovery", test_discovery}};
  for (const auto &[name, run] : tests) {
    const int before = failures;
    run();
    printf("%s %s\n", failures == before ? "ok  " : "FAIL", name);
  }
  printf(failures == 0 ? "all passed\n" : "%d checks failed\n", failures);
  return failures != 0;
}
