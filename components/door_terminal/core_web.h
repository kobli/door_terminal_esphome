#pragma once
// Requests of the web page. Transport and login belong to the host; what is allowed when is decided here.

#include "core_config.h"
#include "core_terminal.h"

namespace doorcore {

class WebHost {
 public:
  virtual ~WebHost() = default;
  // Address, signal, uptime, pins and visible networks
  virtual void describe(JsonObject out) = 0;
};

struct WebResponse {
  enum class Then : uint8_t { NOTHING, RESTART, FACTORY_RESET };  // after the answer was sent
  int status{200};
  std::string body;
  Then then{Then::NOTHING};
};

class WebApi {
 public:
  // setup_only: the hotspot is open. Then nothing but the setup is available, no codes, log or unlatching.
  WebApi(WebHost &host, KvStorage &kv, Terminal &terminal, Config &config, Provisioning &provisioning, bool setup_only)
      : host_(host), kv_(kv), terminal_(terminal), config_(config), provisioning_(provisioning), setup_only_(setup_only) {}

  // target is path and query, e.g. "/api/log?before=20"
  WebResponse handle(const std::string &method, const std::string &target, const std::string &body);

 private:
  void state_(JsonObject out);
  void log_(const std::string &query, JsonObject out);
  void command_(JsonObject in, JsonObject out);
  WebResponse::Then change_config_(JsonObjectConst in, JsonObject out);

  WebHost &host_;
  KvStorage &kv_;
  Terminal &terminal_;
  Config &config_;
  Provisioning &provisioning_;
  bool setup_only_;
};

}  // namespace doorcore
