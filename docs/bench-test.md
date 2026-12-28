# Bench test

Wiring and tests on a breadboard, before anything is connected to a door. Use test codes only.

## Wiring

Unplug the USB cable before changing any wiring. Do not connect a relay, a latch or a keypad's own backlight yet.

| Function | Board pin | Connect to |
|---|---|---|
| Row 1 (1 2 3) | RX2 (GPIO16) | Keypad row 1 |
| Row 2 (4 5 6) | TX2 (GPIO17) | Keypad row 2 |
| Row 3 (7 8 9) | D18 | Keypad row 3 |
| Row 4 (* 0 #) | D19 | Keypad row 4 |
| Column 1 (1 4 7 *) | D21 | Keypad column 1 |
| Column 2 (2 5 8 0) | D22 | Keypad column 2 |
| Column 3 (3 6 9 #) | D23 | Keypad column 3 |
| Latch | D26 | 330 Ω, then LED long leg; short leg to GND |
| Backlight | D27 | 330 Ω, then LED long leg; short leg to GND |
| Off during start-up | D26, D27 | 10 kΩ from each pin to GND |

```
D26 ──┬── 330 Ω ──►|── GND      D27 ──┬── 330 Ω ──►|── GND
      └── 10 kΩ ────── GND            └── 10 kΩ ────── GND
```

- The order of the keypad's wires differs between models. With the keypad disconnected, hold a key and find the two connected
  wires with a multimeter. Keys 1 and 2 share row 1, keys 1 and 4 share column 1.
- The keypad needs no power, only its 7 row and column wires.
- Without a keypad, briefly connect a row pin with a column pin. A bouncing wire can count as several presses.

## Tests

"Access" is the *Access* entity of the device in Home Assistant. Expected values assume default settings.

### A. Without the Home Assistant package

| # | Do this | Expected | OK |
|---|---|---|---|
| 1 | Plug in USB, then press EN (reset) | D26 LED never lights, not even briefly | |
| 2 | Press any key by day (07:00-20:00) | D27 LED flashes briefly | |
| 3 | Set *Backlight on at* to a few minutes ago | D27 stays on; a key press turns it off briefly | |
| 4 | Enter `999#` | Access: `invalid`, length 3; D27 inverts for 0.3 s | |
| 5 | Enter `99`, wait 11 s, then `9#` | `invalid`, length 1 | |
| 6 | Unlock the device in Home Assistant | D26 on for 5 s; `remote_unlatch` | |
| 7 | Set *Unlatch time* to 2, reset the board, unlock again | D26 on for 2 s | |

### B. With the package

Install it first: [home-assistant.md](home-assistant.md).

| # | Do this | Expected | OK |
|---|---|---|---|
| 8 | Create resident code `1234567890`, enter it with `#` | `accepted`: all digit keys are wired correctly | |
| 9 | Enter `99*1234567890#` | `accepted`: `*` clears | |
| 10 | Create guest code `12341` ending in 3 minutes; try it before and after | `accepted`, then `expired` | |
| 11 | Create a code with 1 use, enter it twice | `accepted`, then `used_up` | |
| 12 | Delete a code, then enter it | `invalid` | |

### C. Protection and outages

| # | Do this | Expected | OK |
|---|---|---|---|
| 13 | Enter `999999#` five times, then a correct code | `lockout` and an alert; the correct code is refused for 60 s | |
| 14 | Reset the board during a lockout | Still locked, the time starts again | |
| 15 | Enter `44444#` ten times, waiting out the lockouts | `guest_paused`; guest code refused, resident code works after the lockout | |
| 16 | Press *Resume guest codes* | Guest code works | |
| 17 | Stop the broker, enter a valid code, start the broker | D26 lights; the record reaches Home Assistant afterwards | |
| 18 | Switch the Wi-Fi off, power the board off and on, try a permanent and a time-limited code | Permanent works, time-limited is refused | |
| 19 | Update the firmware over Wi-Fi | D26 LED stays dark the whole time | |

Tests 17 and 18 also disconnect other devices that use the broker or the Wi-Fi.
