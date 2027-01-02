#include "core_keypad.h"

#include <bit>

namespace doorcore {

int KeyScanner::update(uint64_t now_ms, uint32_t closed) {
  if (closed != this->raw_) {
    this->raw_ = closed;
    this->raw_since_ = now_ms;
  }
  if (now_ms - this->raw_since_ < this->debounce_ms_)
    return NONE;
  if (closed == 0) {
    this->reported_ = NONE;
    return NONE;
  }
  if (!std::has_single_bit(closed))
    return NONE;
  const int key = std::countr_zero(closed);
  if (key == this->reported_)
    return NONE;
  this->reported_ = key;
  return key;
}

}  // namespace doorcore
