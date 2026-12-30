#pragma once
// The BOOT button: release after 3 s opens the hotspot, after 10 s resets everything. And the LED on the board next to it.

#include <cstdint>

namespace doorcore {

class HoldButton {
 public:
  enum class Action : uint8_t { NONE, HOTSPOT, FACTORY_RESET };
  static constexpr uint32_t HOTSPOT_MS = 3000;
  static constexpr uint32_t RESET_MS = 10000;
  static constexpr uint32_t DEBOUNCE_MS = 50;

  // Acts on release, so a button that is stuck does nothing.
  Action update(uint64_t now_ms, bool pressed);
  // What releasing the button now would do, for the blinking.
  Action pending() const { return this->pending_; }

 private:
  bool ready_{false};  // seen released since the start
  bool pressed_{false}, raw_{false};
  uint64_t raw_since_{0}, pressed_since_{0};
  Action pending_{Action::NONE};
};

struct BoardState {
  HoldButton::Action button{HoldButton::Action::NONE};  // what releasing it now would do
  bool restarting{false}, hotspot{false}, wifi_connected{false};
};

// Whether the LED on the board is lit now. Button held: slow blinking = hotspot, fast = factory reset. Steady: restarting.
// Every 2 s one short flash: hotspot open, two: no Wi-Fi. Dark: all is well.
bool board_led(const BoardState &state, uint64_t now_ms);

}  // namespace doorcore
