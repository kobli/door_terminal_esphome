#pragma once
// Turns the closed contacts of the keypad into key presses.

#include <cstdint>

namespace doorcore {

class KeyScanner {
 public:
  static constexpr int NONE = -1;

  void set_debounce(uint32_t ms) { this->debounce_ms_ = ms; }
  // Takes the result of one scan, one bit per key. Returns the position of a key once per press, otherwise NONE.
  // Several keys at once count as none until a single one is left.
  int update(uint64_t now_ms, uint32_t closed);

 private:
  uint32_t debounce_ms_{20};
  uint32_t raw_{0};
  uint64_t raw_since_{0};
  int reported_{NONE};  // still held since it was reported
};

}  // namespace doorcore
