#include "core_terminal.h"

#include <algorithm>
#include <cstring>

namespace doorcore {

static constexpr uint32_t ENTRY_TIMEOUT_MS = 10000;
static constexpr uint32_t FAILURE_MEMORY_MS = 3600000;  // failures this long ago no longer count towards a lockout
static constexpr uint32_t LOG_RETRY_MIN_MS = 30000;
static constexpr uint32_t LOG_RETRY_MAX_MS = 600000;
static constexpr size_t LOG_BATCH = 20;

// Survives a reboot, so cutting the power does not end a lockout or a guest pause.
struct LockState {
  uint32_t lockouts;
  uint8_t locked_out;
  uint8_t guest_paused;
  uint8_t reserved[2];
};
static const char *const LOCK_KEY = "lock";
static const char *const LOG_ID_KEY = "logid";
static const char *const LOG_ACK_KEY = "logack";

static uint32_t lockout_ms(const Settings &settings, uint32_t lockouts) {
  uint64_t seconds = static_cast<uint64_t>(settings[LOCKOUT_SECONDS]) << std::min<uint32_t>(lockouts - 1, 20);
  const uint64_t longest = std::max(settings[LOCKOUT_MAX_SECONDS], settings[LOCKOUT_SECONDS]);
  return static_cast<uint32_t>(std::min(seconds, longest) * 1000);
}

static void save_lock_state(KvStorage &kv, uint32_t lockouts, bool locked_out, bool guest_paused) {
  LockState state{lockouts, locked_out, guest_paused, {}};
  kv.save(LOCK_KEY, &state, sizeof(state));
}

void Terminal::setup(uint64_t now_ms) {
  this->now_ = now_ms + 1;
  this->host_.latch(false, 0);
  this->settings_.load(this->kv_);
  this->store_.load();
  this->changes_.load(this->store_, this->host_.random());

  this->log_ok_ = this->log_.begin();
  // The log ID changes when the log starts over, so an archive never mixes up two records with the same number.
  if (this->kv_.load(LOG_ID_KEY, &this->log_id_, sizeof(this->log_id_)) != sizeof(this->log_id_) ||
      this->log_.newest() == 0) {
    this->log_id_ = this->host_.random() | 1;
    this->kv_.save(LOG_ID_KEY, &this->log_id_, sizeof(this->log_id_));
    this->kv_.save(LOG_ACK_KEY, &this->log_acked_, sizeof(this->log_acked_));
  }
  if (this->kv_.load(LOG_ACK_KEY, &this->log_acked_, sizeof(this->log_acked_)) != sizeof(this->log_acked_))
    this->log_acked_ = 0;
  this->log_acked_ = std::min(this->log_acked_, this->log_.newest());

  LockState state{};
  if (this->kv_.load(LOCK_KEY, &state, sizeof(state)) == sizeof(state)) {
    // How long the power was off is unknown, so the full time starts again.
    this->lockouts_ = state.lockouts;
    if (state.locked_out && this->settings_[LOCKOUT_ENABLED] && state.lockouts > 0) {
      this->lockout_until_ = this->now_ + lockout_ms(this->settings_, state.lockouts);
      this->last_failure_ = this->now_;
    }
    if (state.guest_paused && this->settings_[GUEST_LIMIT_ENABLED])
      this->guest_paused_until_ = this->now_ + this->settings_[GUEST_LIMIT_HOURS] * 3600000ULL;
  }
  this->update_backlight_();
  this->log_event_(Event::BOOT, Source::SYSTEM, nullptr);
}

void Terminal::loop(uint64_t now_ms, const Clock &clock) {
  this->now_ = now_ms + 1;
  this->clock_ = clock;

  if (this->latch_until_ != 0 && this->now_ >= this->latch_until_)
    this->close_latch_();
  if (this->entry_deadline_ != 0 && this->now_ >= this->entry_deadline_)
    this->clear_entry_();
  if (this->flash_until_ != 0 && this->now_ >= this->flash_until_)
    this->flash_until_ = 0;
  if (this->lockout_until_ != 0 && this->now_ >= this->lockout_until_) {
    this->lockout_until_ = 0;
    this->last_failure_ = this->now_;
    save_lock_state(this->kv_, this->lockouts_, false, this->guest_paused());
  }
  if ((this->failures_ != 0 || this->lockouts_ != 0) && !this->locked_out() &&
      this->now_ - this->last_failure_ >= FAILURE_MEMORY_MS) {
    this->failures_ = 0;
    if (this->lockouts_ != 0) {
      this->lockouts_ = 0;
      save_lock_state(this->kv_, 0, false, this->guest_paused());
    }
  }
  if (this->guest_paused_until_ != 0 && this->now_ >= this->guest_paused_until_)
    this->resume_guests_(Source::SYSTEM);

  this->update_backlight_();
  if (this->connected_) {
    this->publish_status_();
    this->send_log_();
  }
}

// ---- Keypad

void Terminal::clear_entry_() {
  memset(this->entry_, 0, sizeof(this->entry_));
  this->entry_len_ = 0;
  this->entry_deadline_ = 0;
}

void Terminal::key(char key) {
  if (!this->latch_enabled_)
    return;  // accepting a code would use it up without opening the door
  if (this->locked_out())
    return;  // no reaction at all, so it is clear that typing is pointless
  this->flash_(FLASH_KEY_MS);
  if (this->caps_.enter_key && key == '*') {
    this->clear_entry_();
    return;
  }
  if (this->caps_.enter_key && key == '#') {
    if (this->entry_len_ > 0)
      this->submit_();
    return;
  }
  if (this->caps_.keys.find(key) == std::string::npos)
    return;
  // One digit more than the longest code is kept, so an entry that is too long can never match.
  if (this->entry_len_ < MAX_PIN + 1)
    this->entry_[this->entry_len_++] = key;
  this->entry_deadline_ = this->now_ + ENTRY_TIMEOUT_MS;
  if (!this->caps_.enter_key && this->entry_len_ >= this->settings_[GUEST_LENGTH])
    this->submit_();
}

bool Terminal::counts_as_guest_(const char *pin) const {
  if (this->store_.is_guest_style(pin, this->settings_))
    return true;
  // Guest codes may have other lengths than the suggested one, so guesses at those count as well.
  const size_t len = strlen(pin);
  if (strspn(pin, this->caps_.guest_keys.c_str()) != len)
    return false;
  for (size_t i = 0; i < MAX_CODES; i++) {
    const Code &code = this->store_.entry(i);
    if (code.id != 0 && code.type == CodeType::GUEST && strlen(code.pin) == len)
      return true;
  }
  return false;
}

void Terminal::submit_() {
  char pin[sizeof(this->entry_)];
  memcpy(pin, this->entry_, sizeof(pin));
  const uint8_t length = this->entry_len_;
  this->clear_entry_();

  const Code *code = this->store_.find_pin(pin);
  const bool guest_style = this->counts_as_guest_(pin);
  if (code == nullptr)
    return this->fail_(Event::INVALID, nullptr, length, guest_style, true);
  if (code->type == CodeType::GUEST && this->guest_paused())
    return this->fail_(Event::GUEST_BLOCKED, code, length, guest_style, false);
  if (!code->enabled)
    return this->fail_(Event::DISABLED, code, length, guest_style, true);
  if (code->valid_from != 0 || code->valid_until != 0) {
    if (!this->clock_.valid)
      return this->fail_(Event::CLOCK_UNKNOWN, code, length, guest_style, false);
    if (this->clock_.utc < code->valid_from)
      return this->fail_(Event::NOT_YET_VALID, code, length, guest_style, true);
    if (code->valid_until != 0 && this->clock_.utc >= code->valid_until)
      return this->fail_(Event::EXPIRED, code, length, guest_style, true);
  }
  if (code->max_uses != 0 && code->uses >= code->max_uses)
    return this->fail_(Event::USED_UP, code, length, guest_style, true);

  // Stored before the door opens: a power cut must not turn a one-time code into a reusable one.
  if (!this->store_.count_use(code->id))
    return this->fail_(Event::USED_UP, code, length, guest_style, false);

  this->failures_ = 0;
  if (this->lockouts_ != 0) {
    this->lockouts_ = 0;
    save_lock_state(this->kv_, 0, false, this->guest_paused());
  }
  this->unlatch_();
  this->log_event_(Event::ACCEPTED, Source::KEYPAD, code, length);
  this->publish_state_(code);
  if (code->max_uses != 0)
    this->publish_codes_();
}

void Terminal::fail_(Event event, const Code *code, uint8_t length, bool guest_style, bool counts) {
  this->flash_(FLASH_WRONG_MS);
  this->log_event_(event, Source::KEYPAD, code, length);
  if (!counts)
    return;
  this->last_failure_ = this->now_;

  if (guest_style && this->settings_[GUEST_LIMIT_ENABLED] && !this->guest_paused()) {
    const uint64_t period = this->settings_[GUEST_LIMIT_HOURS] * 3600000ULL;
    auto &list = this->guest_failures_;
    list.push_back(this->now_);
    list.erase(std::remove_if(list.begin(), list.end(), [&](uint64_t t) { return this->now_ - t >= period; }),
               list.end());
    if (list.size() >= this->settings_[GUEST_LIMIT_FAILURES]) {
      list.clear();
      this->guest_paused_until_ = this->now_ + period;
      save_lock_state(this->kv_, this->lockouts_, false, true);
      this->log_event_(Event::GUEST_PAUSED, Source::SYSTEM, nullptr);
    }
  }

  this->failures_++;
  if (this->settings_[LOCKOUT_ENABLED] && this->failures_ >= this->settings_[LOCKOUT_FAILURES]) {
    this->failures_ = 0;
    this->lockouts_++;
    this->lockout_until_ = this->now_ + lockout_ms(this->settings_, this->lockouts_);
    save_lock_state(this->kv_, this->lockouts_, true, this->guest_paused());
    this->log_event_(Event::LOCKOUT, Source::SYSTEM, nullptr);
  }
}

void Terminal::resume_guests_(Source source) {
  this->guest_failures_.clear();
  if (!this->guest_paused())
    return;
  this->guest_paused_until_ = 0;
  save_lock_state(this->kv_, this->lockouts_, this->locked_out(), false);
  this->log_event_(Event::GUEST_RESUMED, source, nullptr);
}

// ---- Outputs

void Terminal::unlatch_() {
  const uint32_t duration = this->settings_[UNLATCH_SECONDS] * 1000;
  this->latch_until_ = this->now_ + duration;
  this->host_.latch(true, duration);
  this->flash_(FLASH_UNLATCH_MS);
}

void Terminal::close_latch_() {
  this->latch_until_ = 0;
  this->host_.latch(false, 0);
  this->publish_state_();
}

void Terminal::flash_(SettingId duration) {
  this->flash_until_ = this->settings_[duration] == 0 ? 0 : this->now_ + this->settings_[duration];
  this->update_backlight_();
}

void Terminal::update_backlight_() {
  const uint32_t on = this->settings_[BACKLIGHT_ON], off = this->settings_[BACKLIGHT_OFF];
  const uint32_t minute = this->clock_.local_minutes;
  bool lit = true;  // clock unknown: a lit keypad by day beats a dark one by night
  if (this->clock_.valid)
    lit = on <= off ? (minute >= on && minute < off) : (minute >= on || minute < off);
  if (this->flash_until_ != 0)
    lit = !lit;
  const uint8_t level = lit ? this->settings_[BACKLIGHT_BRIGHTNESS] : 0;
  if (level != this->backlight_) {
    this->backlight_ = level;
    this->host_.backlight(level);
  }
}

// ---- Log

void Terminal::log_event_(Event event, Source source, const Code *code, uint8_t length) {
  LogRecord record{};
  record.time = this->clock_.valid ? this->clock_.utc : 0;
  record.event = event;
  record.source = source;
  record.length = length;
  if (code != nullptr) {
    record.code_id = code->id;
    record.type = code->type;
    memcpy(record.name, code->name, sizeof(record.name));
  }
  if (!this->log_.append(record))
    this->log_ok_ = false;
  if (this->connected_) {
    JsonDocument doc;
    record_to_json(record, doc.to<JsonObject>());
    this->publish_("/event", doc, false);
  }
}

void Terminal::restart_log_() {
  this->log_sent_ = this->log_acked_;
  this->log_retry_at_ = 0;
  this->log_retry_ms_ = LOG_RETRY_MIN_MS;
}

void Terminal::send_log_() {
  if (this->log_sent_ > this->log_acked_) {  // waiting for a confirmation
    if (this->now_ < this->log_retry_at_)
      return;
    this->log_sent_ = this->log_acked_;
    this->log_retry_ms_ = std::min(this->log_retry_ms_ * 2, LOG_RETRY_MAX_MS);
  }
  if (this->log_.newest() <= this->log_acked_)
    return;
  const auto records = this->log_.read(this->log_acked_ + 1, LOG_BATCH);
  if (records.empty())
    return;
  JsonDocument doc;
  doc["log_id"] = this->log_id_;
  doc["from"] = records.front().seq;
  doc["to"] = records.back().seq;
  doc["lost"] = records.front().seq - this->log_acked_ - 1;
  JsonArray list = doc["records"].to<JsonArray>();
  for (const auto &record : records)
    record_to_json(record, list.add<JsonObject>());
  this->publish_("/log", doc, false);
  this->log_sent_ = records.back().seq;
  this->log_retry_at_ = this->now_ + this->log_retry_ms_;
}

}  // namespace doorcore
