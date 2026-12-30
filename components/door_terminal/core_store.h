#pragma once

#include "core_settings.h"
#include "core_types.h"

#include <vector>

namespace doorcore {

// Codes by installation-wide ID. Each code is one storage entry, so a power cut can only affect the one being written.
class CodeStore {
 public:
  CodeStore(KvStorage &kv, const Capabilities &caps) : kv_(kv), caps_(caps) {}

  void load();
  // Returns nullptr on success, otherwise a machine-readable error.
  const char *put(const Code &code, bool create_only, const Settings &settings);
  bool remove(uint32_t id);
  const Code *find(uint32_t id) const;
  const Code *find_pin(const char *pin) const;
  // Counts one use. False if it could not be stored.
  bool count_use(uint32_t id);
  size_t count() const;
  const Code &entry(size_t index) const { return this->codes_[index]; }

  bool is_guest_style(const char *pin, const Settings &settings) const;

 private:
  const char *check_(const Code &code, const Settings &settings) const;
  int index_(uint32_t id) const;
  bool save_(size_t index, const Code &code);

  KvStorage &kv_;
  const Capabilities &caps_;
  Code codes_[MAX_CODES]{};
};

// Ring buffer of LogRecords in raw flash.
class LogStore {
 public:
  explicit LogStore(FlashRegion &flash) : flash_(flash) {}

  bool begin();
  // Fills in seq and crc.
  bool append(LogRecord &record);
  // Up to max records with seq >= from, oldest first.
  std::vector<LogRecord> read(uint32_t from, size_t max);
  // Up to max records with seq < before, newest first.
  std::vector<LogRecord> read_before(uint32_t before, size_t max);
  uint32_t oldest() const;  // 0 = empty
  uint32_t newest() const { return this->next_seq_ - 1; }

 private:
  static constexpr size_t PER_SECTOR = FlashRegion::SECTOR / sizeof(LogRecord);

  FlashRegion &flash_;
  std::vector<uint32_t> first_seq_;  // per sector, 0 = no valid record
  size_t next_slot_{0};
  uint32_t next_seq_{1};
};

uint32_t crc32(const void *data, size_t len);

}  // namespace doorcore
