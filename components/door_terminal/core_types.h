#pragma once
// Shared types of the door terminal core. The core_* files have no ESPHome dependency, so they also build on a PC.

#include <cstddef>
#include <cstdint>
#include <string>

namespace doorcore {

constexpr size_t MAX_CODES = 50;
constexpr size_t MIN_PIN = 4;
constexpr size_t MAX_PIN = 12;
constexpr size_t MAX_NAME = 39;  // bytes, not characters
// Codes made on the page get numbers from here on until Home Assistant assigns the final one.
constexpr uint32_t TEMPORARY_ID = 0x80000000;

enum class CodeType : uint8_t { RESIDENT = 0, GUEST = 1 };

struct Code {
  uint32_t id;  // 0 = unused entry
  uint32_t valid_from;   // UTC epoch, 0 = no limit
  uint32_t valid_until;  // UTC epoch, 0 = no limit; the code stops working at this second
  uint16_t max_uses;     // 0 = unlimited
  uint16_t uses;
  CodeType type;
  uint8_t enabled;
  char pin[MAX_PIN + 1];
  char name[MAX_NAME + 1];
};

// Stored in flash: append new values, never renumber.
enum class Event : uint8_t {
  BOOT = 1,
  ACCEPTED = 2,
  INVALID = 3,
  EXPIRED = 4,
  NOT_YET_VALID = 5,
  DISABLED = 6,
  USED_UP = 7,
  CLOCK_UNKNOWN = 8,
  GUEST_BLOCKED = 9,
  LOCKOUT = 10,
  GUEST_PAUSED = 11,
  GUEST_RESUMED = 12,
  REMOTE_UNLATCH = 13,
  CODE_SAVED = 14,
  CODE_DELETED = 15,
};
constexpr uint8_t EVENT_MAX = 15;

const char *event_name(Event event);

enum class Source : uint8_t { SYSTEM = 0, KEYPAD = 1, REMOTE = 2, WEB = 3 };

const char *source_name(Source source);

// One access log record, exactly as stored in flash.
struct LogRecord {
  uint32_t seq;
  uint32_t time;  // UTC epoch, 0 = clock unknown
  uint32_t code_id;
  Event event;
  Source source;
  CodeType type;
  uint8_t length;  // digits entered; the digits themselves are never logged
  char name[MAX_NAME + 1];
  uint32_t reserved;
  uint32_t crc;
};
static_assert(sizeof(LogRecord) == 64, "LogRecord layout is part of the flash format");

struct Clock {
  bool valid{false};
  uint32_t utc{0};
  uint16_t local_minutes{0};  // minutes since local midnight
};

// What a device can accept; fixed at build time.
struct Capabilities {
  std::string keys{"0123456789"};
  std::string guest_keys{"0123456789"};
  bool enter_key{true};
};

// Small atomic key-value storage (NVS on the ESP32).
class KvStorage {
 public:
  virtual ~KvStorage() = default;
  // Returns the number of bytes stored under key (0 = missing or larger than max_len).
  virtual size_t load(const char *key, void *data, size_t max_len) = 0;
  virtual bool save(const char *key, const void *data, size_t len) = 0;
  virtual bool erase(const char *key) = 0;
};

// Raw NOR flash region: erase sets a sector to 0xFF, writes only clear bits.
class FlashRegion {
 public:
  static constexpr size_t SECTOR = 4096;
  virtual ~FlashRegion() = default;
  virtual size_t size() const = 0;
  virtual bool read(size_t offset, void *data, size_t len) = 0;
  virtual bool write(size_t offset, const void *data, size_t len) = 0;
  virtual bool erase_sector(size_t offset) = 0;
};

}  // namespace doorcore
