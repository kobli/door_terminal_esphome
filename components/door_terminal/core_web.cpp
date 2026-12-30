#include "core_web.h"

#include <algorithm>
#include <cstdlib>

namespace doorcore {

static constexpr uint32_t LOG_PAGE = 50;

static uint32_t query_number(const std::string &query, const std::string &key, uint32_t fallback) {
  size_t at = 0;
  while (at < query.size()) {
    size_t end = query.find('&', at);
    if (end == std::string::npos)
      end = query.size();
    if (query.compare(at, key.size() + 1, key + "=") == 0) {
      const std::string value = query.substr(at + key.size() + 1, end - at - key.size() - 1);
      if (value.empty() || value.size() > 10 || value.find_first_not_of("0123456789") != std::string::npos)
        return fallback;
      return static_cast<uint32_t>(std::min<unsigned long long>(strtoull(value.c_str(), nullptr, 10), UINT32_MAX));
    }
    at = end + 1;
  }
  return fallback;
}

WebResponse WebApi::handle(const std::string &method, const std::string &target, const std::string &body) {
  const size_t mark = target.find('?');
  const std::string path = target.substr(0, mark), query = mark == std::string::npos ? "" : target.substr(mark + 1);
  WebResponse response;
  JsonDocument doc;
  JsonObject out = doc.to<JsonObject>();
  auto fail = [&](int status, const char *error) {
    response.status = status;
    out["ok"] = false;
    out["error"] = error;
  };

  if (method == "GET") {
    if (path == "/api/state") {
      this->state_(out);
    } else if (path == "/api/log" && !this->setup_only_) {
      this->log_(query, out);
    } else {
      fail(path == "/api/log" ? 403 : 404, path == "/api/log" ? "setup_only" : "not_found");
    }
  } else if (method != "POST") {
    fail(405, "not_found");
  } else {
    JsonDocument in;
    if (deserializeJson(in, body) || !in.is<JsonObject>()) {
      fail(400, "bad_json");
    } else if (path == "/api/config") {
      response.then = this->change_config_(in.as<JsonObjectConst>(), out);
    } else if (path == "/api/command") {
      if (this->setup_only_) {
        fail(403, "setup_only");
      } else {
        this->command_(in.as<JsonObject>(), out);
      }
    } else if (path == "/api/reset") {
      // Before the first setup there is nobody who could be asked for a password.
      if (!this->config_.configured()) {
        fail(403, "setup_only");
      } else if (in["factory_reset"] != true) {
        fail(400, "bad_value");
      } else {
        out["ok"] = true;
        response.then = WebResponse::Then::FACTORY_RESET;
      }
    } else {
      fail(404, "not_found");
    }
  }
  serializeJson(doc, response.body);
  return response;
}

void WebApi::state_(JsonObject out) {
  out["setup_only"] = this->setup_only_;
  out["configured"] = this->config_.configured();
  out["code_count"] = this->terminal_.code_count();
  this->config_.to_json(out["config"].to<JsonObject>());
  this->terminal_.capabilities_to_json(out["capabilities"].to<JsonObject>());
  this->host_.describe(out["device"].to<JsonObject>());
  if (this->setup_only_)
    return;
  out["codes_read_only"] = this->config_.mqtt.enabled();
  JsonObject status = out["status"].to<JsonObject>();
  this->terminal_.status_to_json(status);
  status["unlatched"] = this->terminal_.latch_active();
  status["time"] = this->terminal_.time();
  this->terminal_.codes_to_json(out["codes"].to<JsonArray>(), true);
  this->terminal_.settings_to_json(out["settings"].to<JsonObject>());
  JsonArray defs = out["setting_defs"].to<JsonArray>();
  for (size_t i = 0; i < SETTING_COUNT; i++) {
    const SettingDef &def = setting_def(i);
    JsonObject d = defs.add<JsonObject>();
    d["key"] = def.key;
    d["label"] = def.label;
    d["kind"] = def.kind == SettingKind::BOOLEAN ? "boolean" : def.kind == SettingKind::TIME ? "time" : "number";
    if (def.kind == SettingKind::NUMBER) {
      d["min"] = def.min;
      d["max"] = def.max;
    }
    if (def.unit != nullptr)
      d["unit"] = def.unit;
  }
}

void WebApi::log_(const std::string &query, JsonObject out) {
  const uint32_t before = query_number(query, "before", UINT32_MAX);
  const uint32_t limit = std::clamp<uint32_t>(query_number(query, "limit", LOG_PAGE), 1, LOG_PAGE);
  JsonArray list = out["records"].to<JsonArray>();
  const auto records = this->terminal_.log_before(before, limit);
  for (const auto &record : records)
    record_to_json(record, list.add<JsonObject>());
  out["more"] = !records.empty() && records.back().seq > this->terminal_.oldest_log();
}

void WebApi::command_(JsonObject in, JsonObject out) {
  const char *error = nullptr;
  if (!in["pin_code"].isUnbound()) {
    if (this->config_.mqtt.enabled()) {
      error = "managed_by_mqtt";
    } else if (in["pin_code"].is<JsonObject>() && in["pin_code"]["user"].isNull()) {
      in["pin_code"]["user"] = this->terminal_.free_code_id();
      in["pin_code"]["mode"] = "create";
    }
  } else if (!in["log_ack"].isUnbound()) {
    error = "unknown_command";  // only the archive in Home Assistant may confirm records
  }
  if (error != nullptr) {
    out["ok"] = false;
    out["error"] = error;
    return;
  }
  this->terminal_.command(in, out, Source::WEB);
}

WebResponse::Then WebApi::change_config_(JsonObjectConst in, JsonObject out) {
  Config next = this->config_;
  const char *error = next.change(in);
  const size_t codes = this->terminal_.code_count();
  const bool clears = next.clear_codes && !this->config_.clear_codes;
  if (error == nullptr && clears && codes > 0 && in["delete_codes"] != true) {
    error = "confirm_delete_codes";
    out["codes"] = codes;
  }
  if (error == nullptr) {
    const bool new_wifi = next.wifi_ssid != this->config_.wifi_ssid || next.wifi_password != this->config_.wifi_password;
    if (!next.save(this->kv_)) {
      error = "storage_error";
    } else if (new_wifi) {
      this->provisioning_.forget_wifi();
    }
  }
  out["ok"] = error == nullptr;
  if (error != nullptr) {
    out["error"] = error;
    return WebResponse::Then::NOTHING;
  }
  this->config_ = next;
  return WebResponse::Then::RESTART;
}

}  // namespace doorcore
