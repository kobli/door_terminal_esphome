#include "core_store.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace doorcore {

const char *event_name(Event event) {
  switch (event) {
    case Event::BOOT: return "boot";
    case Event::ACCEPTED: return "accepted";
    case Event::INVALID: return "invalid";
    case Event::EXPIRED: return "expired";
    case Event::NOT_YET_VALID: return "not_yet_valid";
    case Event::DISABLED: return "disabled";
    case Event::USED_UP: return "used_up";
    case Event::CLOCK_UNKNOWN: return "clock_unknown";
    case Event::GUEST_BLOCKED: return "guest_blocked";
    case Event::LOCKOUT: return "lockout";
    case Event::GUEST_PAUSED: return "guest_paused";
    case Event::GUEST_RESUMED: return "guest_resumed";
    case Event::REMOTE_UNLATCH: return "remote_unlatch";
    case Event::CODE_SAVED: return "code_saved";
    case Event::CODE_DELETED: return "code_deleted";
  }
  return "unknown";
}

const char *source_name(Source source) {
  switch (source) {
    case Source::SYSTEM: return "system";
    case Source::KEYPAD: return "keypad";
    case Source::REMOTE: return "remote";
    case Source::WEB: return "web";
  }
  return "unknown";
}

// ---- CodeStore

static void entry_key(char (&key)[8], size_t index) { snprintf(key, sizeof(key), "c%02u", static_cast<unsigned>(index)); }

void CodeStore::load() {
  for (size_t i = 0; i < MAX_CODES; i++) {
    char key[8];
    entry_key(key, i);
    Code code{};
    const bool ok = this->kv_.load(key, &code, sizeof(code)) == sizeof(code);
    code.pin[MAX_PIN] = '\0';
    code.name[MAX_NAME] = '\0';
    this->codes_[i] = ok ? code : Code{};
  }
}

int CodeStore::index_(uint32_t id) const {
  for (size_t i = 0; i < MAX_CODES; i++) {
    if (this->codes_[i].id == id)
      return static_cast<int>(i);
  }
  return -1;
}

const Code *CodeStore::find(uint32_t id) const {
  const int index = id == 0 ? -1 : this->index_(id);
  return index < 0 ? nullptr : &this->codes_[index];
}

const Code *CodeStore::find_pin(const char *pin) const {
  for (const auto &code : this->codes_) {
    if (code.id != 0 && strcmp(code.pin, pin) == 0)
      return &code;
  }
  return nullptr;
}

size_t CodeStore::count() const {
  size_t count = 0;
  for (const auto &code : this->codes_)
    count += code.id != 0;
  return count;
}

bool CodeStore::is_guest_style(const char *pin, const Settings &settings) const {
  const size_t len = strlen(pin);
  return len == settings[GUEST_LENGTH] && strspn(pin, this->caps_.guest_keys.c_str()) == len;
}

const char *CodeStore::check_(const Code &code, const Settings &settings) const {
  const size_t len = strlen(code.pin);
  if (code.id == 0)
    return "bad_id";
  if (len == 0)
    return "pin_missing";
  if (strspn(code.pin, this->caps_.keys.c_str()) != len)
    return "key_not_available";
  // Without an Enter key the device checks as soon as enough keys were pressed, so only one length can work.
  if (!this->caps_.enter_key && len != settings[GUEST_LENGTH])
    return "bad_length";
  if (code.type == CodeType::GUEST) {
    if (!this->is_guest_style(code.pin, settings))
      return "not_a_guest_code";
  } else if (this->caps_.enter_key && len < settings[RESIDENT_MIN_LENGTH]) {
    return "bad_length";
  }
  if (code.valid_until != 0 && code.valid_until <= code.valid_from)
    return "bad_validity";
  const Code *same_pin = this->find_pin(code.pin);
  if (same_pin != nullptr && same_pin->id != code.id)
    return "duplicate_pin";
  return nullptr;
}

const char *CodeStore::put(const Code &code, bool create_only, const Settings &settings) {
  if (const char *error = this->check_(code, settings))
    return error;
  int index = this->index_(code.id);
  // The same PIN again is a repeated command whose answer got lost, not a collision.
  if (index >= 0 && create_only && strcmp(this->codes_[index].pin, code.pin) != 0)
    return "id_in_use";
  if (index < 0)
    index = this->index_(0);
  if (index < 0)
    return "full";
  return this->save_(index, code) ? nullptr : "storage_error";
}

bool CodeStore::save_(size_t index, const Code &code) {
  char key[8];
  entry_key(key, index);
  if (!this->kv_.save(key, &code, sizeof(code)))
    return false;
  this->codes_[index] = code;
  return true;
}

bool CodeStore::remove(uint32_t id) {
  const int index = id == 0 ? -1 : this->index_(id);
  if (index < 0)
    return true;  // already gone, so repeating a deletion is harmless
  char key[8];
  entry_key(key, index);
  if (!this->kv_.erase(key))
    return false;
  this->codes_[index] = Code{};
  return true;
}

bool CodeStore::count_use(uint32_t id) {
  const int index = this->index_(id);
  if (index < 0)
    return false;
  Code code = this->codes_[index];
  if (code.max_uses == 0)
    return true;
  code.uses++;
  return this->save_(index, code);
}

// ---- LogStore

uint32_t crc32(const void *data, size_t len) {
  uint32_t crc = 0xFFFFFFFF;
  const auto *bytes = static_cast<const uint8_t *>(data);
  for (size_t i = 0; i < len; i++) {
    crc ^= bytes[i];
    for (int bit = 0; bit < 8; bit++)
      crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
  }
  return ~crc;
}

static uint32_t record_crc(const LogRecord &record) { return crc32(&record, offsetof(LogRecord, crc)); }

static bool record_valid(const LogRecord &record) {
  return record.seq != 0 && record.seq != 0xFFFFFFFF && record.crc == record_crc(record);
}

static bool record_erased(const LogRecord &record) {
  const auto *bytes = reinterpret_cast<const uint8_t *>(&record);
  for (size_t i = 0; i < sizeof(record); i++) {
    if (bytes[i] != 0xFF)
      return false;
  }
  return true;
}

bool LogStore::begin() {
  const size_t sectors = this->flash_.size() / FlashRegion::SECTOR;
  if (sectors < 2)
    return false;
  this->first_seq_.assign(sectors, 0);
  this->next_seq_ = 1;
  this->next_slot_ = 0;
  std::vector<LogRecord> buf(PER_SECTOR);
  for (size_t s = 0; s < sectors; s++) {
    if (!this->flash_.read(s * FlashRegion::SECTOR, buf.data(), FlashRegion::SECTOR))
      return false;
    size_t used = 0;  // slots up to the last one that is not erased, torn writes included
    uint32_t last = 0;
    for (size_t i = 0; i < PER_SECTOR; i++) {
      if (record_erased(buf[i]))
        continue;
      used = i + 1;
      if (!record_valid(buf[i]))
        continue;
      if (this->first_seq_[s] == 0)
        this->first_seq_[s] = buf[i].seq;
      last = buf[i].seq;
    }
    if (last >= this->next_seq_) {
      this->next_seq_ = last + 1;
      this->next_slot_ = (s * PER_SECTOR + used) % (sectors * PER_SECTOR);
    }
  }
  return true;
}

bool LogStore::append(LogRecord &record) {
  if (this->first_seq_.empty())
    return false;
  const size_t sector = this->next_slot_ / PER_SECTOR;
  if (this->next_slot_ % PER_SECTOR == 0) {
    this->first_seq_[sector] = 0;
    if (!this->flash_.erase_sector(sector * FlashRegion::SECTOR))
      return false;
  }
  record.seq = this->next_seq_;
  record.reserved = 0;
  record.crc = record_crc(record);
  const size_t offset = this->next_slot_ * sizeof(LogRecord);
  // The slot counts as used even if the write fails: it may be partly written.
  this->next_slot_ = (this->next_slot_ + 1) % (this->first_seq_.size() * PER_SECTOR);
  if (!this->flash_.write(offset, &record, sizeof(record)))
    return false;
  this->next_seq_++;
  if (this->first_seq_[sector] == 0)
    this->first_seq_[sector] = record.seq;
  return true;
}

uint32_t LogStore::oldest() const {
  uint32_t oldest = 0;
  for (uint32_t seq : this->first_seq_) {
    if (seq != 0 && (oldest == 0 || seq < oldest))
      oldest = seq;
  }
  return oldest;
}

std::vector<LogRecord> LogStore::read(uint32_t from, size_t max) {
  std::vector<LogRecord> out;
  if (this->oldest() == 0 || from > this->newest())
    return out;
  if (from < this->oldest())
    from = this->oldest();
  size_t sector = 0;
  uint32_t best = 0;
  for (size_t s = 0; s < this->first_seq_.size(); s++) {
    if (this->first_seq_[s] != 0 && this->first_seq_[s] <= from && this->first_seq_[s] > best) {
      best = this->first_seq_[s];
      sector = s;
    }
  }
  for (size_t n = 0; n < this->first_seq_.size() && out.size() < max; n++) {
    const size_t s = (sector + n) % this->first_seq_.size();
    if (this->first_seq_[s] < best)
      continue;  // unused, or older than where we started
    for (size_t i = 0; i < PER_SECTOR && out.size() < max; i++) {
      LogRecord record;
      if (!this->flash_.read((s * PER_SECTOR + i) * sizeof(record), &record, sizeof(record)))
        return out;
      if (record_valid(record) && record.seq >= from)
        out.push_back(record);
    }
  }
  return out;
}

std::vector<LogRecord> LogStore::read_before(uint32_t before, size_t max) {
  std::vector<LogRecord> out;
  const uint32_t oldest = this->oldest();
  uint32_t end = std::min(before, this->next_seq_);  // exclusive
  while (oldest != 0 && end > oldest && out.size() < max) {
    const uint32_t wanted = static_cast<uint32_t>(max - out.size());
    const uint32_t from = end - oldest > wanted ? end - wanted : oldest;
    const auto part = this->read(from, wanted);
    for (auto it = part.rbegin(); it != part.rend(); ++it) {
      if (it->seq < end)
        out.push_back(*it);
    }
    end = from;  // damaged records leave gaps, so continue before them
  }
  return out;
}

}  // namespace doorcore
