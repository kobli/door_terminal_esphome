#include "core_button.h"
#include "core_keypad.h"
#include "core_web.h"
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
  CHECK(r.add(1, "123") == "bad_length");
  CHECK(r.add(1, "123", "\"type\":\"guest\"") == "bad_length");
  CHECK(r.add(1, "98760") == "" && r.opens("98760#") && r.set(R"({"pin_code":{"user":1,"user_enabled":false,"pin_code":null}})") == "");
  CHECK(r.add(1, "12345a") == "key_not_available");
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

static void test_lengths() {
  Rig r;
  r.connect();
  CHECK(r.add(1, "1234", "\"type\":\"guest\"") == "");
  CHECK(r.add(2, "4321", "\"type\":\"resident\"") == "");
  CHECK(r.add(3, "123412341234", "\"type\":\"guest\"") == "");
  CHECK(r.add(4, "12345", "\"type\":\"resident\"") == "");  // begins with code 1, # tells them apart
  for (const char *keys : {"1234#", "4321#", "123412341234#", "12345#"})
    CHECK(r.opens(keys));
  r.run(HOUR);
  for (int i = 0; i < 10; i++) {
    r.opens("4444#");  // as long as guest code 1, so this counts as guessing it
    r.run(HOUR + 1);
  }
  CHECK(r.t->guest_paused());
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

// ---- Web page

static const char *const SETUP = R"({"name":"front-door","password":"long enough 1","wifi":{"ssid":"Home","password":"wifi-secret"},
 "timezone":{"name":"Europe/Prague","offset":-3600,"summer":-7200,"start":[1,3,5,0,0,7200],"end":[1,10,5,0,0,10800]},
 "relay":"low"})";

struct WebRig : Rig, WebHost {
  Config config;
  Provisioning provisioning{kv};
  std::unique_ptr<WebApi> api;
  WebResponse::Then then{};
  int status{0};

  WebRig() { restart(); }
  // What the device does at every start
  void restart() {
    config.load(kv);
    provisioning.begin(config, ms);
    boot();
    t->number_old_codes(config.mqtt.enabled());
    t->set_latch_enabled(config.relay != Relay::UNKNOWN);
    api = std::make_unique<WebApi>(*this, kv, *t, config, provisioning, provisioning.hotspot());
  }
  void describe(JsonObject out) override { out["ip"] = "192.0.2.1"; }
  JsonDocument call(const std::string &method, const std::string &target, const std::string &body = "") {
    const WebResponse response = api->handle(method, target, body);
    JsonDocument doc;
    CHECK(!deserializeJson(doc, response.body));
    for (const char *secret : {"long enough 1", "wifi-secret", "broker-secret"})
      CHECK(response.body.find(secret) == std::string::npos);
    status = response.status;
    then = response.then;
    return doc;
  }
  std::string post(const std::string &path, const std::string &body) {
    JsonDocument doc = call("POST", "/api/" + path, body);
    return doc["ok"] == true ? "" : doc["error"].as<std::string>();
  }
  void setup() {
    CHECK(post("config", SETUP) == "");
    CHECK(then == WebResponse::Then::RESTART);
    restart();
  }
};

static void test_web_setup() {
  WebRig r;
  CHECK(r.provisioning.hotspot());
  JsonDocument state = r.call("GET", "/api/state");
  CHECK(state["setup_only"] == true && state["configured"] == false && state["device"]["ip"] == "192.0.2.1");
  CHECK(state["codes"].isNull() && state["settings"].isNull());
  CHECK(r.post("command", R"({"state":"UNLOCK"})") == "setup_only" && r.status == 403);
  CHECK(r.post("reset", R"({"factory_reset":true})") == "setup_only");
  r.call("GET", "/api/log");
  CHECK(r.status == 403);
  // Everything needed must be there
  CHECK(r.post("config", R"({"name":"front-door"})") == "password_missing");
  CHECK(r.post("config", R"({"password":"long enough 1"})") == "bad_ssid");
  CHECK(r.then == WebResponse::Then::NOTHING && r.kv.data.count("config") == 0);
  r.setup();
  CHECK(!r.provisioning.hotspot());
  CHECK(r.config.name == "front-door" && r.config.relay == Relay::ACTIVE_LOW && r.config.timezone.end.month == 10);
  state = r.call("GET", "/api/state");
  CHECK(state["setup_only"] == false && state["config"]["password_set"] == true && state["config"]["relay"] == "low");
  CHECK(state["settings"]["unlatch_seconds"] == 5 && state["setting_defs"].size() == SETTING_COUNT);
  r.call("GET", "/api/other");
  CHECK(r.status == 404);
  r.call("PUT", "/api/config", "{}");
  CHECK(r.status == 405);
  CHECK(r.post("config", "nonsense") == "bad_json");
  r.kv.broken = true;
  CHECK(r.post("config", R"({"name":"other"})") == "storage_error" && r.config.name == "front-door");
}

static void test_web_config_rules() {
  WebRig r;
  r.setup();
  const std::pair<const char *, const char *> bad[] = {
      {R"({"name":"Front Door"})", "bad_name"}, {R"({"name":"-a"})", "bad_name"}, {R"({"name":""})", "bad_name"},
      {R"({"name":"a/b"})", "bad_name"}, {R"({"password":"short"})", "bad_password"}, {R"({"password":null})", "bad_password"},
      {R"({"wifi":{"ssid":"Other"}})", "wifi_password_missing"}, {R"({"wifi":{"ssid":"Other","password":"123"}})", "bad_wifi_password"},
      {R"({"wifi":{"ssid":""}})", "bad_ssid"}, {R"({"relay":"maybe"})", "bad_relay"},
      {R"({"timezone":{"name":"X","offset":99999999}})", "bad_timezone"},
      {R"({"timezone":{"name":"X","offset":0,"summer":0,"start":[1,13,5,0,0,0],"end":[1,10,5,0,0,0]}})", "bad_timezone"},
      {R"({"mqtt":{"host":""}})", "bad_mqtt_host"}, {R"({"mqtt":{"host":"mqtt://x"}})", "bad_mqtt_host"},
      {R"({"mqtt":{"host":"x","port":70000}})", "bad_mqtt_port"}, {R"({"mqtt":{"host":"x","tls":true}})", "bad_mqtt_ca"},
      {R"({"mqtt":{"host":"x","tls":true,"ca":"-----BEGIN CERTIFICATE-----\n-----END CERTIFICATE-----\n-----BEGIN PRIVATE KEY-----"}})", "bad_mqtt_ca"},
  };
  for (const auto &[body, error] : bad) {
    const std::string got = r.post("config", body);
    if (got != error)
      printf("  %s: %s\n", body, got.c_str());
    CHECK(got == error);
  }
  CHECK(r.config.name == "front-door" && !r.config.mqtt.enabled());
  CHECK(r.post("config", R"({"wifi":{"ssid":"Open","password":""}})") == "");
  // The display name may be anything readable and does not change the technical one
  CHECK(display_name(r.config, "front-door") == "Front door");
  CHECK(r.post("config", R"({"display_name":"Hlavní vchod"})") == "" && r.config.name == "front-door");
  r.restart();
  CHECK(display_name(r.config, r.config.name) == "Hlavní vchod");
  CHECK(r.call("GET", "/api/state")["config"]["display_name"] == "Hlavní vchod");
  CHECK(r.post("config", "{\"display_name\":\"" + std::string(65, 'x') + "\"}") == "bad_display_name");
  CHECK(r.post("config", R"({"display_name":"a\nb"})") == "bad_display_name");
  CHECK(r.post("config", R"({"display_name":""})") == "" && display_name(r.config, "front-door") == "Front door");

  // The stored broker password goes only to the broker it was meant for, and never in the clear after TLS
  const std::string ca = R"("tls":true,"ca":"-----BEGIN CERTIFICATE-----\nx\n-----END CERTIFICATE-----\n")";
  CHECK(r.post("config", R"({"mqtt":{"host":"broker","username":"door","password":"broker-secret",)" + ca + "}}") == "");
  CHECK(r.config.mqtt.port == 8883);
  CHECK(r.post("config", R"({"mqtt":{"host":"evil"}})") == "mqtt_password_missing");
  CHECK(r.post("config", R"({"mqtt":{"tls":false}})") == "mqtt_password_missing");
  CHECK(r.post("config", R"({"mqtt":{"username":"door2"}})") == "" && r.config.mqtt.password == "broker-secret");
}

static void test_mqtt_name() {
  WebRig r;
  r.setup();
  CHECK(device_id(r.config, "front-door") == "front-door");
  CHECK(r.post("config", R"({"mqtt":{"host":"broker","name":"front door"}})") == "bad_mqtt_name");
  CHECK(r.post("config", R"({"mqtt":{"host":"broker","name":"a/b"}})") == "bad_mqtt_name");
  CHECK(r.post("config", R"({"mqtt":{"host":"broker","name":"a#"}})") == "bad_mqtt_name");
  CHECK(r.post("config", R"({"mqtt":{"host":"broker"}})") == "" && device_id(r.config, r.config.name) == "front-door");
  // A new name and address leave the device in MQTT alone
  CHECK(r.post("config", R"({"name":"hlavni-vchod","display_name":"Hlavní vchod"})") == "");
  r.restart();
  CHECK(r.config.name == "hlavni-vchod" && device_id(r.config, r.config.name) == "front-door");
  CHECK(r.post("config", R"({"mqtt":{"name":"Front_Door"}})") == "");
  r.restart();
  CHECK(device_id(r.config, r.config.name) == "Front_Door");
  CHECK(r.call("GET", "/api/state")["config"]["mqtt"]["name"] == "Front_Door");
  // Settings of the firmware that had only one name
  const std::string old = R"({"name":"front-door","password":"long enough 1","ssid":"Home","relay":1,"mqtt":{"host":"broker","port":1883}})";
  r.kv.save("config", old.data(), old.size());
  r.restart();
  CHECK(device_id(r.config, r.config.name) == "front-door");
  CHECK(r.post("config", R"({"name":"other","timezone":{"name":"UTC","offset":0}})") == "");
  r.restart();
  CHECK(r.config.name == "other" && device_id(r.config, r.config.name) == "front-door");
}

static void test_web_codes() {
  WebRig r;
  r.setup();
  CHECK(r.post("command", R"({"pin_code":{"pin_code":"123456","name":"Anna"}})") == "");
  CHECK(r.post("command", R"({"pin_code":{"pin_code":"123456","name":"Again"}})") == "duplicate_pin");
  CHECK(r.post("command", R"({"pin_code":{"pin_code":"654321","name":"Ben"}})") == "");
  JsonDocument state = r.call("GET", "/api/state");
  CHECK(state["codes"].size() == 2 && state["codes"][1]["pin_code"] == "654321");
  const std::string anna = std::to_string(state["codes"][0]["id"].as<uint32_t>());
  CHECK(r.opens("654321#"));
  CHECK(r.post("command", "{\"pin_code\":{\"user\":" + anna + R"(,"user_enabled":false,"pin_code":null}})") == "");
  CHECK(!r.opens("123456#"));
  CHECK(r.post("command", R"({"log_ack":1})") == "unknown_command");
  CHECK(r.post("command", R"({"settings":{"unlatch_seconds":7}})") == "" && r.t->settings()[UNLATCH_SECONDS] == 7);

  // Unlatching works right after MQTT connected: a request of the page is never an old message
  r.t->on_connect();
  CHECK(r.set(R"({"state":"UNLOCK"})") == "just_connected");
  CHECK(r.post("command", R"({"state":"UNLOCK"})") == "" && r.host.latch_on);
  r.run(31000);
  CHECK(r.post("command", R"({"settings":{"remote_unlatch":false}})") == "");
  CHECK(r.post("command", R"({"state":"UNLOCK"})") == "remote_unlatch_disabled" && !r.host.latch_on);
  JsonDocument log = r.call("GET", "/api/log?limit=4");
  CHECK(log["records"].size() == 4 && log["more"] == true);
  CHECK(log["records"][0]["event_type"] == "remote_unlatch" && log["records"][0]["source"] == "web");
}

// ---- Codes changed on the page while Home Assistant manages them too

struct SyncRig : WebRig {
  SyncRig() {
    setup();
    connect();
  }
  JsonDocument codes() {
    host.sent.clear();
    t->on_get(R"({"codes":true})", 14);
    JsonDocument doc;
    CHECK(!deserializeJson(doc, last("/codes")));
    CHECK(last("/codes").find("pin_code") == std::string::npos);
    return doc;
  }
  std::string page(const std::string &fields) { return post("command", "{\"pin_code\":{" + fields + "}}"); }
  std::string remote(const std::string &fields) { return set("{\"pin_code\":{" + fields + "}}"); }
  bool told() { return !last("/codes").empty(); }
};

static std::string num(JsonVariantConst value) { return std::to_string(value.as<uint32_t>()); }

static void test_page_changes() {
  SyncRig r;
  CHECK(r.codes()["deleted"].is<JsonArray>() && r.codes()["deleted"].size() == 0);
  CHECK(r.remote(R"("user":7,"pin_code":"777777","name":"Anna")").empty());
  r.t->on_disconnect();
  CHECK(r.page(R"("pin_code":"777777","name":"X")") == "duplicate_pin");
  CHECK(r.page(R"("pin_code":"888888","name":"Ben","max_uses":3)").empty());
  CHECK(r.page(R"("user":7,"pin_code":"777777","name":"Anna","mode":"replace")").empty());  // no change at all
  r.connect();
  JsonDocument list = r.codes();
  CHECK(list["codes"].size() == 2 && list["codes"][0]["local_change"].isNull());
  const std::string ben = num(list["codes"][1]["id"]), first = num(list["codes"][1]["local_change"]);
  CHECK(list["codes"][1]["id"].as<uint32_t>() >= TEMPORARY_ID && first != "0");
  CHECK(r.opens("888888#"));

  // Commands that do not know the change are refused, and so are those that know an older one
  CHECK(r.page("\"user\":" + ben + R"(,"pin_code":"888888","name":"Benjamin","max_uses":3)").empty());
  const std::string second = num(r.codes()["codes"][1]["local_change"]);
  CHECK(second != first);
  const std::string rename = R"("user":8,"pin_code":"888888","name":"Benjamin","max_uses":3,"replaces":)" + ben;
  CHECK(r.remote(rename) == "changed_locally" && r.remote(rename + ",\"local_change\":" + first) == "changed_locally");
  CHECK(!r.told());
  const size_t events = r.events().size();
  CHECK(r.remote(rename + ",\"local_change\":" + second).empty() && r.told());
  CHECK(r.events().size() == events);  // only the number changed
  list = r.codes();
  CHECK(list["codes"].size() == 2 && list["codes"][1]["id"] == 8 && list["codes"][1]["uses"] == 1);
  CHECK(list["codes"][1]["local_change"].isNull());
  CHECK(r.remote(rename + ",\"local_change\":" + second).empty() && !r.told());  // repeated
  CHECK(r.page("\"user\":" + ben + R"(,"pin_code":"999999","name":"Old form")") == "no_such_code");
  CHECK(r.page("\"user\":" + ben + R"(,"user_enabled":false,"pin_code":null)") == "no_such_code");
  CHECK(r.remote(R"("user":7,"pin_code":"777777","name":"Anna","replaces":8)") == "id_in_use");

  // Deletion
  CHECK(r.page(R"("user":7,"user_enabled":false,"pin_code":null)").empty() && !r.opens("777777#"));
  CHECK(r.call("GET", "/api/state")["open_deletions"] == 1);
  r.restart();
  r.connect();
  list = r.codes();
  CHECK(list["deleted"].size() == 1 && list["deleted"][0]["id"] == 7 && list["deleted"][0]["name"] == "Anna");
  const std::string gone = num(list["deleted"][0]["local_change"]);
  CHECK(r.remote(R"("user":7,"pin_code":"777777","name":"Anna")") == "changed_locally" && !r.opens("777777#"));
  CHECK(r.remote(R"("user":7,"user_enabled":false,"pin_code":null)") == "changed_locally");
  CHECK(r.remote(R"("user":7,"user_enabled":false,"pin_code":null,"local_change":)" + gone).empty() && r.told());
  CHECK(r.codes()["deleted"].size() == 0);
  CHECK(r.remote(R"("user":7,"user_enabled":false,"pin_code":null)").empty() && !r.told());
  CHECK(r.remote(R"("user":7,"pin_code":"777777","name":"Anna","replaces":"x")") == "bad_value");
}

static void test_mqtt_on_and_off() {
  const std::string on = R"({"mqtt":{"host":"broker","username":"door","password":"broker-secret"}})";
  SyncRig r;
  // From Home Assistant, then without it, then with it again: like a long outage
  CHECK(r.remote(R"("user":7,"pin_code":"777777","name":"Anna")").empty());
  CHECK(r.remote(R"("user":8,"pin_code":"888888","name":"Ben")").empty());
  CHECK(r.remote(R"("user":9,"pin_code":"999999","name":"Cyril")").empty());
  CHECK(r.post("config", on) == "" && r.post("config", R"({"mqtt":null})") == "");
  r.restart();
  CHECK(r.page(R"("pin_code":"555555","name":"New")").empty());
  CHECK(r.page(R"("user":8,"pin_code":"888888","name":"Benjamin")").empty());
  CHECK(r.page(R"("user":9,"user_enabled":false,"pin_code":null)").empty());
  CHECK(r.post("config", on) == "" && r.then == WebResponse::Then::RESTART);
  r.restart();
  r.connect();
  JsonDocument list = r.codes();
  CHECK(list["codes"].size() == 3 && list["deleted"].size() == 1 && list["deleted"][0]["id"] == 9);
  CHECK(list["codes"][0]["id"] == 7 && list["codes"][0]["local_change"].isNull());
  CHECK(list["codes"][1]["id"] == 8 && !list["codes"][1]["local_change"].isNull());
  CHECK(list["codes"][2]["id"].as<uint32_t>() >= TEMPORARY_ID && !list["codes"][2]["local_change"].isNull());
  CHECK(r.opens("777777#") && r.opens("888888#") && r.opens("555555#") && !r.opens("999999#"));
  // Older firmware had stored that all codes should go
  JsonDocument config;
  CHECK(!deserializeJson(config, r.kv.data["config"]));
  config["clear_codes"] = true;
  r.kv.data["config"].clear();
  serializeJson(config, r.kv.data["config"]);
  r.restart();
  CHECK(r.t->code_count() == 3);
}

static void test_codes_of_older_firmware() {
  for (const bool mqtt : {false, true}) {
    for (int writes = 0; writes < 12; writes++) {
      SyncRig r;
      for (int n = 1; n <= 3; n++)
        CHECK(r.remote("\"user\":" + std::to_string(n) + ",\"max_uses\":5,\"pin_code\":\"12345" + std::to_string(n) + "\"").empty());
      if (mqtt)
        CHECK(r.post("config", R"({"mqtt":{"host":"broker"}})") == "");
      CHECK(r.opens("123452#"));
      r.kv.data.erase("numbered");
      r.kv.writes_left = writes;
      r.restart();
      r.kv.writes_left = -1;
      r.restart();
      const std::string stored = r.kv.data["c00"];
      r.restart();
      CHECK(r.kv.data["c00"] == stored);  // only once
      r.connect();
      JsonDocument list = r.codes();
      CHECK(list["codes"].size() == 3 && list["codes"][1]["uses"] == 1);
      std::vector<uint32_t> ids;
      for (JsonObject code : list["codes"].as<JsonArray>()) {
        ids.push_back(code["id"]);
        CHECK((code["id"].as<uint32_t>() >= TEMPORARY_ID) == !mqtt && code["local_change"].isNull() == mqtt);
      }
      std::sort(ids.begin(), ids.end());
      CHECK(std::unique(ids.begin(), ids.end()) == ids.end());
      CHECK(r.opens("123451#") && r.opens("123452#") && r.opens("123453#"));
    }
  }
}

static void test_full_change_list() {
  SyncRig r;
  auto pin = [](int n) { return std::to_string(100000 + n); };
  for (int n = 1; n <= 50; n++)
    CHECK(r.remote("\"user\":" + std::to_string(n) + ",\"pin_code\":\"" + pin(n) + "\"").empty());
  auto remove = [&](const std::string &id) { return r.page("\"user\":" + id + R"(,"user_enabled":false,"pin_code":null)"); };
  for (int n = 1; n <= 50; n++)
    CHECK(remove(std::to_string(n)).empty());
  // Codes made and deleted on the page, with nobody to confirm
  for (int n = 0; n < 120; n++) {
    CHECK(r.page("\"pin_code\":\"" + pin(500 + n) + "\"").empty());
    CHECK(remove(num(r.codes()["codes"][0]["id"])).empty());
  }
  JsonDocument list = r.codes();
  int kept = 0;
  for (JsonObject item : list["deleted"].as<JsonArray>())
    kept += item["id"].as<uint32_t>() <= 50;
  CHECK(kept == 50 && list["deleted"].size() == ChangeStore::MAX);
  // Only deletions that matter
  for (int n = 101; n <= 150; n++) {
    CHECK(r.remote("\"user\":" + std::to_string(n) + ",\"pin_code\":\"" + pin(n) + "\"").empty());
    CHECK(remove(std::to_string(n)).empty());
  }
  CHECK(r.remote(R"("user":200,"pin_code":"654321")").empty());
  CHECK(remove("200") == "too_many_changes" && r.opens("654321#"));
}

// Whatever was written when the power failed: codes stay usable, and every difference to before is reported.
static void test_page_change_power_cut() {
  const std::pair<const char *, bool> steps[] = {
      {R"("pin_code":"555555","name":"New")", false}, {R"("user":7,"pin_code":"666666","name":"Edited")", false},
      {R"("user":7,"user_enabled":false,"pin_code":null)", false},
      {R"("user":9,"pin_code":"888888","name":"Ben","replaces":ID,"local_change":CHANGE)", true},
      {R"("user":ID,"user_enabled":false,"pin_code":null,"local_change":CHANGE)", true}};
  for (const auto &[step, remote] : steps) {
    for (int writes = 0; writes < 6; writes++) {
      SyncRig r;
      CHECK(r.remote(R"("user":7,"pin_code":"777777","name":"Anna")").empty());
      CHECK(r.page(R"("pin_code":"888888","name":"Ben")").empty());
      JsonDocument before = r.codes();
      std::string command = step;
      for (const auto &[from, key] : {std::pair{"ID", "id"}, std::pair{"CHANGE", "local_change"}}) {
        const size_t at = command.find(from);
        if (at != std::string::npos)
          command.replace(at, strlen(from), num(before["codes"][1][key]));
      }
      r.kv.writes_left = writes;
      const std::string error = remote ? r.remote(command) : r.page(command);
      const bool finished = r.kv.writes_left != 0;
      r.kv.writes_left = -1;
      r.restart();
      r.connect();
      JsonDocument after = r.codes();
      if (finished)
        CHECK(error.empty());
      std::vector<uint32_t> ids;
      for (JsonObject code : after["codes"].as<JsonArray>()) {
        ids.push_back(code["id"]);
        const bool known = code["id"] == 7 && code["name"] == "Anna";
        CHECK(known || code["id"] == 9 || !code["local_change"].isNull());
      }
      auto has = [&](uint32_t id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
      for (JsonObject gone : after["deleted"].as<JsonArray>())
        CHECK(!has(gone["id"]));
      CHECK(has(7) || after["deleted"].size() == 1);
      if (error.empty() && command.find("user\":7,\"user_enabled") != std::string::npos)
        CHECK(!has(7));
      if (!remote || command.find("replaces") != std::string::npos)
        CHECK(r.opens("888888#"));
    }
  }
}

static void test_no_relay_no_latch() {
  Rig r;
  r.connect();
  CHECK(r.set(R"({"pin_code":{"user":1,"pin_code":"123456","max_uses":1}})").empty());
  r.t->set_latch_enabled(false);
  CHECK(!r.opens("123456#"));
  r.run(10000);
  CHECK(r.set(R"({"state":"UNLOCK"})") == "not_set_up" && !r.host.latch_on);
  r.t->set_latch_enabled(true);
  CHECK(r.opens("123456#"));  // the refused try did not use it up
}

static void test_log_pages() {
  Rig r;
  r.connect();
  CHECK(r.set(R"({"settings":{"lockout_enabled":false}})").empty());
  for (int i = 0; i < 300; i++)
    r.type("9#");
  const uint32_t oldest = r.t->oldest_log();
  CHECK(oldest > 1);
  uint32_t before = UINT32_MAX, expected = 0, count = 0;
  while (true) {
    const auto page = r.t->log_before(before, 50);
    if (page.empty())
      break;
    for (const auto &record : page) {
      CHECK(expected == 0 || record.seq == expected);
      expected = record.seq - 1;
      count++;
    }
    before = page.back().seq;
  }
  CHECK(expected == oldest - 1 && count >= 128);
  // A damaged record is skipped, not the end of the list
  const auto page = r.t->log_before(UINT32_MAX, 5);
  for (size_t i = 0; i + 64 <= r.flash.mem.size(); i += 64) {
    if (memcmp(&r.flash.mem[i], &page[2].seq, 4) == 0)
      r.flash.mem[i + 8] ^= 1;
  }
  const auto damaged = r.t->log_before(UINT32_MAX, 5);
  CHECK(damaged.size() == 5 && damaged[2].seq == page[3].seq && damaged[4].seq == page[4].seq - 1);
}

static void test_hotspot() {
  WebRig r;
  CHECK(!r.provisioning.loop(r.ms + 24 * HOUR, false));  // waits for the setup as long as it takes
  r.setup();
  // Wi-Fi that never worked: back to the hotspot, for ten minutes
  uint64_t start = r.ms;
  r.provisioning.begin(r.config, start);
  CHECK(!r.provisioning.loop(start + 89000, false));
  CHECK(r.provisioning.loop(start + 90000, false));
  r.provisioning.begin(r.config, start);
  CHECK(r.provisioning.hotspot() && !r.provisioning.loop(start + 599000, false) && r.provisioning.loop(start + 600000, false));
  r.provisioning.begin(r.config, start);
  CHECK(!r.provisioning.hotspot());
  // Once it worked, losing it never opens the hotspot
  CHECK(!r.provisioning.loop(start + 1000, true));
  CHECK(!r.provisioning.loop(start + 24 * HOUR, false));
  r.provisioning.begin(r.config, start);
  CHECK(!r.provisioning.loop(start + 24 * HOUR, false));
  // New Wi-Fi settings start over; other changes do not
  CHECK(r.post("config", R"({"name":"other"})") == "");
  r.provisioning.begin(r.config, start);
  CHECK(!r.provisioning.loop(start + HOUR, false));
  CHECK(r.post("config", R"({"wifi":{"ssid":"New","password":"wifi-secret"}})") == "");
  r.provisioning.begin(r.config, start);
  CHECK(r.provisioning.loop(start + HOUR, false));
  // With the button: setup only, codes stay
  r.restart();
  CHECK(r.provisioning.hotspot() && r.config.configured());
  CHECK(r.call("GET", "/api/state")["codes"].isNull());
  CHECK(r.post("reset", "{}") == "bad_value" && r.then == WebResponse::Then::NOTHING);
  CHECK(r.post("reset", R"({"factory_reset":true})") == "" && r.then == WebResponse::Then::FACTORY_RESET);
}

static void test_button() {
  using Action = HoldButton::Action;
  HoldButton button;
  uint64_t ms = 0;
  // Holds for a time, then releases; returns what happened
  auto hold = [&](uint32_t duration) {
    Action result = Action::NONE;
    auto step = [&](uint32_t time, bool pressed) {
      for (const uint64_t end = ms + time; ms < end; ms += 10) {
        const Action action = button.update(ms, pressed);
        if (action != Action::NONE) {
          CHECK(result == Action::NONE && !pressed);
          result = action;
        }
      }
    };
    step(duration, true);
    step(200, false);
    return result;
  };
  CHECK(hold(20000) == Action::NONE);  // held since the start
  CHECK(hold(30) == Action::NONE && hold(2900) == Action::NONE);
  CHECK(hold(3100) == Action::HOTSPOT && hold(9900) == Action::HOTSPOT);
  CHECK(hold(10100) == Action::FACTORY_RESET);
  CHECK(hold(100) == Action::NONE && button.pending() == Action::NONE);
}

static void test_keypad() {
  KeyScanner scanner;
  uint64_t ms = 0;
  // Scans every 10 ms for a time; returns the reported keys
  auto scan = [&](uint32_t duration, uint32_t closed) {
    std::vector<int> keys;
    for (const uint64_t end = ms + duration; ms < end; ms += 10) {
      const int key = scanner.update(ms, closed);
      if (key != KeyScanner::NONE)
        keys.push_back(key);
    }
    return keys;
  };
  using Keys = std::vector<int>;
  const Keys none;
  auto bit = [](int key) { return uint32_t{1} << key; };
  CHECK(scan(100, 0) == none);
  for (int key = 0; key < 12; key++) {
    CHECK(scan(1000, bit(key)) == Keys{key});  // once, however long it is held
    CHECK(scan(50, 0) == none);
  }
  CHECK(scan(50, bit(3)) == Keys{3} && scan(50, 0) == none && scan(50, bit(3)) == Keys{3});  // the same key twice
  CHECK(scan(50, 0) == none);
  // Bouncing while pressing and releasing
  for (int i = 0; i < 5; i++)
    CHECK(scan(10, bit(5)) == none && scan(10, 0) == none);
  CHECK(scan(50, bit(5)) == Keys{5});
  for (int i = 0; i < 5; i++)
    CHECK(scan(10, 0) == none && scan(10, bit(5)) == none);
  CHECK(scan(50, 0) == none);
  // A phantom contact shorter than the debounce time, alone and next to a held key
  CHECK(scan(20, bit(6)) == none && scan(50, 0) == none);
  CHECK(scan(50, bit(1)) == Keys{1} && scan(10, bit(1) | bit(6)) == none && scan(50, bit(1)) == none);
  CHECK(scan(50, 0) == none);
  // Two keys at once: nothing until one is left
  CHECK(scan(200, bit(0) | bit(1)) == none && scan(50, bit(1)) == Keys{1} && scan(50, 0) == none);
  // The next key before the first is released
  CHECK(scan(50, bit(0)) == Keys{0} && scan(50, bit(0) | bit(4)) == none && scan(50, bit(4)) == Keys{4});
  CHECK(scan(50, 0) == none);
}

static void test_board_led() {
  using Action = HoldButton::Action;
  // Number of flashes and lit time within 2 s
  auto look = [](BoardState state) {
    int flashes = 0, lit = 0;
    bool before = board_led(state, 9999);
    for (uint64_t ms = 10000; ms < 12000; ms++) {
      const bool now = board_led(state, ms);
      flashes += now && !before;
      lit += now;
      before = now;
    }
    return std::make_pair(flashes, lit);
  };
  CHECK(look({Action::HOTSPOT, false, true, false}) == std::make_pair(2, 1000));
  CHECK(look({Action::FACTORY_RESET, false, false, true}) == std::make_pair(10, 1000));
  CHECK(look({Action::NONE, true, true, false}) == std::make_pair(0, 2000));
  CHECK(look({Action::NONE, false, true, false}) == std::make_pair(1, 100));
  CHECK(look({Action::NONE, false, false, false}) == std::make_pair(2, 200));
  CHECK(look({Action::NONE, false, false, true}) == std::make_pair(0, 0));
}

int main() {
  const std::pair<const char *, std::function<void()>> tests[] = {
      {"accept and reject", test_accept_and_reject}, {"code rules", test_code_rules}, {"validity", test_validity},
      {"max uses", test_max_uses}, {"lockout", test_lockout}, {"lockout cap", test_lockout_cap},
      {"guest limit", test_guest_limit}, {"no enter key", test_no_enter_key}, {"lengths", test_lengths}, {"unlatch", test_unlatch},
      {"backlight", test_backlight}, {"log ring", test_log_ring}, {"log power cut", test_log_power_cut},
      {"log delivery", test_log_delivery}, {"no digits leak", test_no_digits_leak}, {"bad input", test_bad_input},
      {"discovery", test_discovery}, {"web setup", test_web_setup}, {"web config rules", test_web_config_rules},
      {"MQTT name", test_mqtt_name}, {"web codes", test_web_codes}, {"page changes", test_page_changes}, {"MQTT on and off", test_mqtt_on_and_off},
      {"codes of older firmware", test_codes_of_older_firmware}, {"full change list", test_full_change_list},
      {"page change, power cut", test_page_change_power_cut}, {"no relay, no latch", test_no_relay_no_latch},
      {"log pages", test_log_pages}, {"hotspot", test_hotspot}, {"button", test_button}, {"keypad", test_keypad},
      {"board LED", test_board_led}};
  for (const auto &[name, run] : tests) {
    const int before = failures;
    run();
    printf("%s %s\n", failures == before ? "ok  " : "FAIL", name);
  }
  printf(failures == 0 ? "all passed\n" : "%d checks failed\n", failures);
  return failures != 0;
}
