#include "door_web.h"

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <esp_app_desc.h>
#include <lwip/sockets.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

namespace esphome::door_terminal {

static const char *const TAG = "door_terminal.web";
static constexpr size_t MAX_BODY = 8192;
static constexpr size_t MAX_PEM = 1024;
static constexpr uint32_t ANSWER_TIMEOUT_MS = 5000;
static constexpr size_t IMAGE_CHECK = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t);

// ---- DNS of the hotspot

void HotspotDns::start(uint32_t address) {
  this->address_ = address;
  this->socket_ = ::socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in any{};
  any.sin_family = AF_INET;
  any.sin_port = htons(53);
  any.sin_addr.s_addr = address;  // only for the hotspot's own clients
  if (this->socket_ >= 0 && ::bind(this->socket_, reinterpret_cast<sockaddr *>(&any), sizeof(any)) != 0) {
    ::close(this->socket_);
    this->socket_ = -1;
  }
  if (this->socket_ < 0)
    ESP_LOGW(TAG, "No DNS in the hotspot; open the page by its address");
}

void HotspotDns::loop() {
  if (this->socket_ < 0)
    return;
  uint8_t packet[256];
  static constexpr size_t HEADER = 12, ANSWER = 16;
  sockaddr_in from{};
  socklen_t from_len = sizeof(from);
  const ssize_t len = ::recvfrom(this->socket_, packet, sizeof(packet) - ANSWER, MSG_DONTWAIT,
                                 reinterpret_cast<sockaddr *>(&from), &from_len);
  // Only a plain query with one question
  if (len < static_cast<ssize_t>(HEADER + 5) || (packet[2] & 0xF8) != 0 || packet[4] != 0 || packet[5] != 1)
    return;
  size_t end = HEADER;
  while (end < static_cast<size_t>(len) && packet[end] != 0) {
    if (packet[end] > 63)
      return;
    end += packet[end] + 1;
  }
  end += 5;  // end of the name, type and class
  if (end > static_cast<size_t>(len))
    return;
  const bool wants_ipv4 = packet[end - 4] == 0 && packet[end - 3] == 1;
  packet[2] = 0x84 | (packet[2] & 1);  // an authoritative answer
  packet[3] = 0;
  memset(packet + 6, 0, 6);  // additional records of the query are dropped
  if (wants_ipv4) {
    packet[7] = 1;
    const uint8_t answer[ANSWER - 4] = {0xC0, HEADER, 0, 1, 0, 1, 0, 0, 0, 10, 0, 4};
    memcpy(packet + end, answer, sizeof(answer));
    memcpy(packet + end + sizeof(answer), &this->address_, 4);
    end += ANSWER;
  }
  ::sendto(this->socket_, packet, end, MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&from), from_len);
}

// ---- Certificate

bool DoorWeb::load_certificate_() {
  auto load = [this](const char *name) {
    std::string value(MAX_PEM, '\0');
    value.resize(this->kv_->load(name, value.data(), value.size()));
    return value;
  };
  this->certificate_ = load("cert");
  this->key_ = load("certkey");
  // Made for the name of the terminal, so a new name needs a new one
  return !this->certificate_.empty() && !this->key_.empty() && load("certname") == this->host_;
}

bool DoorWeb::make_certificate_() {
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attributes, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
  psa_set_key_bits(&attributes, 256);
  psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_EXPORT);
  psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
  mbedtls_svc_key_id_t id;
  if (psa_crypto_init() != PSA_SUCCESS || psa_generate_key(&attributes, &id) != PSA_SUCCESS)
    return false;
  mbedtls_pk_context key;
  mbedtls_x509write_cert cert;
  mbedtls_pk_init(&key);
  mbedtls_x509write_crt_init(&cert);
  auto buffer = std::make_unique<unsigned char[]>(MAX_PEM);
  const auto text = reinterpret_cast<const char *>(buffer.get());

  int error = mbedtls_pk_copy_from_psa(id, &key);
  psa_destroy_key(id);
  if (error == 0 && (error = mbedtls_pk_write_key_pem(&key, buffer.get(), MAX_PEM)) == 0)
    this->key_ = text;

  uint8_t serial[16];
  random_bytes(serial, sizeof(serial));
  serial[0] = (serial[0] & 0x7F) | 0x40;  // positive and without leading zeros
  const std::string subject = "CN=" + this->host_;
  mbedtls_x509_san_list name{};
  name.node.type = MBEDTLS_X509_SAN_DNS_NAME;
  name.node.san.unstructured_name.p = reinterpret_cast<unsigned char *>(this->host_.data());
  name.node.san.unstructured_name.len = this->host_.size();
  mbedtls_x509write_crt_set_version(&cert, MBEDTLS_X509_CRT_VERSION_3);
  mbedtls_x509write_crt_set_md_alg(&cert, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(&cert, &key);
  mbedtls_x509write_crt_set_issuer_key(&cert, &key);
  if (error == 0)
    error = mbedtls_x509write_crt_set_serial_raw(&cert, serial, sizeof(serial));
  if (error == 0)
    error = mbedtls_x509write_crt_set_subject_name(&cert, subject.c_str());
  if (error == 0)
    error = mbedtls_x509write_crt_set_issuer_name(&cert, subject.c_str());
  // The clock may not be set yet, so the dates are fixed.
  if (error == 0)
    error = mbedtls_x509write_crt_set_validity(&cert, "20260101000000", "20491231235959");
  if (error == 0)
    error = mbedtls_x509write_crt_set_basic_constraints(&cert, 0, -1);
  if (error == 0)
    error = mbedtls_x509write_crt_set_subject_alternative_name(&cert, &name);
  if (error == 0 && (error = mbedtls_x509write_crt_pem(&cert, buffer.get(), MAX_PEM)) == 0)
    this->certificate_ = text;
  mbedtls_platform_zeroize(buffer.get(), MAX_PEM);
  mbedtls_x509write_crt_free(&cert);
  mbedtls_pk_free(&key);
  if (error != 0) {
    ESP_LOGE(TAG, "The certificate could not be made: %d", error);
    return false;
  }
  // The name goes last: without it the others are not used.
  return this->kv_->erase("certname") && this->kv_->save("certkey", this->key_.data(), this->key_.size()) &&
         this->kv_->save("cert", this->certificate_.data(), this->certificate_.size()) &&
         this->kv_->save("certname", this->host_.data(), this->host_.size());
}

// ---- Component

void DoorWeb::prepare(doorcore::WebApi *api, doorcore::KvStorage *kv, const doorcore::Config &config,
                      const std::string &host, bool hotspot) {
  this->api_ = api;
  this->kv_ = kv;
  this->password_ = config.password;
  this->host_ = host + ".local";
  this->hotspot_ = hotspot;
}

void DoorWeb::setup() {
  auto *wifi = wifi::global_wifi_component;
  if (this->api_ == nullptr) {  // the terminal could not start
    this->mark_failed();
    return;
  }
  if (this->hotspot_) {
    wifi->clear_sta();  // the placeholder, see DoorTerminal::start_network_()
    wifi->set_keep_scan_results(true);
  }
  wifi->enable();

  if (!this->hotspot_) {
    if (!this->load_certificate_() && !this->make_certificate_()) {
      // Never fall back to HTTP: codes and the password would be readable in the network.
      ESP_LOGE(TAG, "No certificate, the page is not available");
      this->mark_failed();
      return;
    }
    this->base_->set_ssl_credentials(this->certificate_.c_str(), this->key_.c_str());
  }
  this->base_->set_port(this->hotspot_ ? 80 : 443);
  if (!this->password_.empty()) {
    this->base_->set_auth_username("admin");
    this->base_->set_auth_password(this->password_.c_str());
  }
  // The page itself holds nothing secret. Everything under /api/ goes through the login and the origin check.
  class Page final : public AsyncWebHandler {
   public:
    bool canHandle(AsyncWebServerRequest *request) const override { return true; }
    void handleRequest(AsyncWebServerRequest *request) override {
      if (request->method() != HTTP_GET) {
        request->send(404);
        return;
      }
      auto *response = request->beginResponse(200, "text/html; charset=utf-8", WEB_PAGE, WEB_PAGE_SIZE);
      response->addHeader("Content-Encoding", "gzip");
      response->addHeader("Cache-Control", "no-cache");
      response->addHeader("X-Content-Type-Options", "nosniff");
      response->addHeader("Content-Security-Policy",
                          "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                          "connect-src 'self'; form-action 'none'; base-uri 'none'; frame-ancestors 'none'");
      request->send(response);
    }
  };
  this->base_->add_handler(this);
  this->base_->add_handler_without_auth(new Page());
  this->base_->init();
  // The server's task normally comes before the main loop. A secure connection takes it up to 0.5 s of calculation, in
  // which key presses would be lost.
  if (TaskHandle_t task = xTaskGetHandle("httpd"))
    vTaskPrioritySet(task, uxTaskPriorityGet(nullptr));
  this->scan_at_ = millis() + 3000;
}

void DoorWeb::loop() {
  if (this->hotspot_) {
    auto *wifi = wifi::global_wifi_component;
    if (this->scan_at_ != 0 && wifi->is_ap_active() && static_cast<int32_t>(millis() - this->scan_at_) >= 0) {
      const esp_ip4_addr_t address = wifi->wifi_soft_ap_ip();
      this->dns_.start(address.addr);
      this->scan_at_ = 0;
      wifi->start_scanning();
    }
    this->dns_.loop();
  }
  if (this->image_installed_.exchange(false))
    this->on_action_(doorcore::WebResponse::Then::RESTART);

  std::shared_ptr<Job> job;
  {
    LockGuard guard(this->mutex_);
    if (this->jobs_.empty())
      return;
    job = std::move(this->jobs_.front());
    this->jobs_.pop_front();
  }
  uint8_t waiting = Job::WAITING;
  // Nobody waits for a cancelled request any more. In particular it must not open the door later.
  if (!job->state.compare_exchange_strong(waiting, Job::RUNNING))
    return;
  job->response = this->api_->handle(job->method, job->target, job->body);
  const auto then = job->response.then;
  xSemaphoreGive(job->done);
  if (then != doorcore::WebResponse::Then::NOTHING)
    this->on_action_(then);
}

// ---- Requests, in the server's task

static std::string path_of(AsyncWebServerRequest *request) {
  char buffer[AsyncWebServerRequest::URL_BUF_SIZE];
  return request->url_to(buffer).str();
}

bool DoorWeb::canHandle(AsyncWebServerRequest *request) const { return path_of(request).compare(0, 5, "/api/") == 0; }

void DoorWeb::send_(AsyncWebServerRequest *request, int status, const std::string &body) {
  auto *response = request->beginResponse(status, "application/json", body);
  response->addHeader("Cache-Control", "no-store");
  request->send(response);
}

void DoorWeb::handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
  if (path_of(request) == "/api/firmware") {
    this->firmware_chunk_(data, len, index, total);
    return;
  }
  if (index == 0) {
    this->body_.clear();
    this->body_too_long_ = total > MAX_BODY;
  }
  if (!this->body_too_long_)
    this->body_.append(reinterpret_cast<const char *>(data), len);
}

void DoorWeb::handleRequest(AsyncWebServerRequest *request) {
  const bool post = request->method() == HTTP_POST;
  if (post && path_of(request) == "/api/firmware") {
    this->firmware_done_(request);
    return;
  }
  auto job = std::make_shared<Job>();
  if (request->contentLength() > 0)  // otherwise the body could be left over from a request that broke off
    std::swap(job->body, this->body_);
  this->body_.clear();
  if (post && this->body_too_long_) {
    this->body_too_long_ = false;
    this->send_(request, 400, R"({"ok":false,"error":"bad_json"})");
    return;
  }
  job->method = post ? "POST" : request->method() == HTTP_GET ? "GET" : "OTHER";
  job->target = static_cast<httpd_req_t *>(*request)->uri;
  {
    LockGuard guard(this->mutex_);
    this->jobs_.push_back(job);
  }
  App.wake_loop_threadsafe();
  if (xSemaphoreTake(job->done, pdMS_TO_TICKS(ANSWER_TIMEOUT_MS)) != pdTRUE) {
    uint8_t waiting = Job::WAITING;
    if (job->state.compare_exchange_strong(waiting, Job::CANCELLED) ||
        xSemaphoreTake(job->done, pdMS_TO_TICKS(ANSWER_TIMEOUT_MS)) != pdTRUE) {
      this->send_(request, 503, R"({"ok":false,"error":"busy"})");
      return;
    }
  }
  this->send_(request, job->response.status, job->response.body);
}

// ---- Firmware

void DoorWeb::firmware_chunk_(uint8_t *data, size_t len, size_t index, size_t total) {
  if (index == 0) {
    if (this->image_handle_ != 0)
      esp_ota_abort(this->image_handle_);  // an upload that broke off
    this->image_handle_ = 0;
    this->image_start_.clear();
    this->image_partition_ = esp_ota_get_next_update_partition(nullptr);
    this->image_ok_ = !this->hotspot_ && !this->password_.empty() && this->image_partition_ != nullptr &&
                      total > IMAGE_CHECK && total <= this->image_partition_->size;
    this->uploading_ = this->image_ok_;
  }
  if (!this->image_ok_)
    return;
  if (this->image_handle_ == 0) {
    // Look at the description of the firmware before anything is written.
    this->image_start_.append(reinterpret_cast<const char *>(data), len);
    if (this->image_start_.size() < IMAGE_CHECK)
      return;
    esp_app_desc_t description;
    memcpy(&description, this->image_start_.data() + IMAGE_CHECK - sizeof(description), sizeof(description));
    const auto *running = esp_app_get_description();
    this->image_ok_ = static_cast<uint8_t>(this->image_start_[0]) == ESP_IMAGE_HEADER_MAGIC &&
                      description.magic_word == ESP_APP_DESC_MAGIC_WORD &&
                      strncmp(description.project_name, running->project_name, sizeof(description.project_name)) == 0;
    // This firmware answered a request with the right password, so it works and need not be rolled back.
    if (this->image_ok_)
      esp_ota_mark_app_valid_cancel_rollback();
    this->image_ok_ = this->image_ok_ && esp_ota_begin(this->image_partition_, OTA_WITH_SEQUENTIAL_WRITES,
                                                       &this->image_handle_) == ESP_OK;
    if (this->image_ok_)
      this->image_ok_ =
          esp_ota_write(this->image_handle_, this->image_start_.data(), this->image_start_.size()) == ESP_OK;
    this->image_start_.clear();
    this->image_start_.shrink_to_fit();
    return;
  }
  this->image_ok_ = esp_ota_write(this->image_handle_, data, len) == ESP_OK;
}

void DoorWeb::firmware_done_(AsyncWebServerRequest *request) {
  bool ok = this->image_ok_ && this->image_handle_ != 0;
  if (ok) {
    // Checks the whole image. The old firmware stays active if anything is wrong.
    ok = esp_ota_end(this->image_handle_) == ESP_OK && esp_ota_set_boot_partition(this->image_partition_) == ESP_OK;
  } else if (this->image_handle_ != 0) {
    esp_ota_abort(this->image_handle_);
  }
  this->image_handle_ = 0;
  this->image_ok_ = false;
  this->uploading_ = false;
  ESP_LOGI(TAG, "Firmware upload %s", ok ? "installed" : "refused");
  this->send_(request, ok ? 200 : 400, ok ? R"({"ok":true})" : R"({"ok":false,"error":"bad_firmware"})");
  this->image_installed_ = ok;
}

}  // namespace esphome::door_terminal
