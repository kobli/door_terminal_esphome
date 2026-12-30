#include "core_button.h"

namespace doorcore {

HoldButton::Action HoldButton::update(uint64_t now_ms, bool pressed) {
  if (pressed != this->raw_) {
    this->raw_ = pressed;
    this->raw_since_ = now_ms;
  }
  if (now_ms - this->raw_since_ >= DEBOUNCE_MS && this->raw_ != this->pressed_) {
    this->pressed_ = this->raw_;
    if (this->pressed_) {
      this->pressed_since_ = this->raw_since_;
    } else {
      const Action action = this->ready_ ? this->pending_ : Action::NONE;
      this->pending_ = Action::NONE;
      this->ready_ = true;
      return action;
    }
  }
  if (!this->pressed_ && !this->raw_ && now_ms - this->raw_since_ >= DEBOUNCE_MS)
    this->ready_ = true;
  // While the contact is bouncing or opening, the time does not run on.
  if (this->pressed_ && this->raw_ && this->ready_) {
    const uint64_t held = now_ms - this->pressed_since_;
    this->pending_ = held >= RESET_MS ? Action::FACTORY_RESET : held >= HOTSPOT_MS ? Action::HOTSPOT : Action::NONE;
  }
  return Action::NONE;
}

bool board_led(const BoardState &state, uint64_t now_ms) {
  if (state.button == HoldButton::Action::FACTORY_RESET)
    return now_ms / 100 % 2 == 0;
  if (state.button == HoldButton::Action::HOTSPOT)
    return now_ms / 500 % 2 == 0;
  if (state.restarting)
    return true;
  const uint32_t at = now_ms % 2000;
  if (state.hotspot)
    return at < 100;
  return !state.wifi_connected && (at < 100 || (at >= 300 && at < 400));
}

}  // namespace doorcore
