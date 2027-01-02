# Bench test

Wiring and tests on a breadboard, before anything is connected to a door. Use test codes only.

## Wiring

Unplug the USB cable before changing any wiring. Do not connect a relay, a latch or a keypad's own backlight yet.

The board seen from its pin side and the wire colours of the keypads: [wiring.pdf](wiring.pdf) ([HTML](wiring.html)).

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
- Pull-downs of 2.2-10 kΩ and LED resistors of 180-330 Ω work as well.

### Without a keypad

Run each of the 7 pins to its own breadboard strip. Plug one end of a wire into a column and briefly touch a row with the
other end. Never touch 3V3, VIN, GND, D26 or D27 with it.

| | Column 1 (D21) | Column 2 (D22) | Column 3 (D23) |
|---|---|---|---|
| **Row 1 (RX2)** | 1 | 2 | 3 |
| **Row 2 (TX2)** | 4 | 5 | 6 |
| **Row 3 (D18)** | 7 | 8 | 9 |
| **Row 4 (D19)** | `*` | 0 | `#` |

- A bouncing wire counts as several presses; the length in *Access* shows it. Clear with `*` and start again.
- Codes from column 3 need only one moving wire end: `999999` (resident), `666666` (1 use), `9` and `33333` (wrong codes).
  `33331` is a guest code that differs from the wrong one.

## Results

| Date | Setup | Result |
|---|---|---|
| 2026-12-29 | Hadex M432F, wire instead of a keypad, LEDs instead of latch and backlight, Home Assistant 2026.12.3 | All passed, except the time-limited code in test 18: skipped |
| 2026-12-30 | Same board, trial firmware for HTTPS | Lowest free memory 68 KB with 4 browser connections and MQTT over TLS. MQTT with and without TLS, hotspot, network list, relay polarity and certificate work. One MQTT reconnect under this load |
| 2026-12-30 | Same board, new firmware | Passed: 25, factory reset, setup through the hotspot, update on the page, LED on the board, MQTT without TLS. The others of part D are open |
| 2027-01-02 | Real keypad on the 3-4 m cable of door 1, firmware with ESPHome's keypad scanner | Failed: only key 7 always worked, key 0 about 1 time in 10. Led to the own scanner |
| 2027-01-02 | Same keypad and cable, no extra resistors, firmware with the own scanner (100 µs wait) | The keypad works |

## Tests

"Access" is the *Access* entity of the device in Home Assistant. Expected values assume default settings.

### A. Without the key manager

| # | Do this | Expected | OK |
|---|---|---|---|
| 1 | Plug in USB, then press EN (reset) | D26 LED never lights, not even briefly | |
| 2 | Press any key by day (07:00-20:00) | D27 LED flashes briefly | |
| 3 | Set *Backlight on at* to a few minutes ago | D27 stays on; a key press turns it off briefly | |
| 4 | Enter `999#` | Access: `invalid`, length 3; D27 inverts for 0.3 s | |
| 5 | Enter `99`, wait 11 s, then `9#` | `invalid`, length 1 | |
| 6 | Unlock the device in Home Assistant | D26 on for 5 s; `remote_unlatch` | |
| 7 | Set *Unlatch time* to 2, reset the board, unlock again | D26 on for 2 s | |

### B. With the key manager

Install it first, see `docs/usage.md` in `hass_key_manager`.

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
| 13 | Enter a correct code (clears earlier failures), then a wrong one five times, then the correct one | `lockout` and an alert. For 60 s the keypad does not react to keys, not even with D27 | |
| 14 | Reset the board during a lockout | Still locked, the time starts again | |
| 15 | Enter `44444#` ten times, waiting out the lockouts | `guest_paused`; guest code refused, resident code works after the lockout | |
| 16 | Press *Resume guest codes* | Guest code works | |
| 17 | Stop the broker, enter a valid code, start the broker | D26 lights; the record reaches Home Assistant afterwards | |
| 18 | Switch the Wi-Fi off, power the board off and on, try a permanent and a time-limited code | Permanent works, time-limited is refused | |
| 19 | Update the firmware over Wi-Fi | D26 LED stays dark the whole time | |

Tests 17 and 18 also disconnect other devices that use the broker or the Wi-Fi.

### D. Web page, hotspot and button

With LEDs, not with a relay or latch. Tests 20-22 follow [manual.md](manual.md) word by word; correct it where it is unclear.

| # | Do this | Expected | OK |
|---|---|---|---|
| 20 | Flash with `dev/flash.sh`, enter an old code | D26 stays dark, no reaction to keys | |
| 21 | Set up from a phone: page opens by itself, wrong Wi-Fi password on purpose | After about 2 min the hotspot is back, now with the page password | |
| 22 | Correct the password, open `https://<name>.local`, log in | Page with all sections; the pins under *Installation* are right | |
| 23 | Create a code and enter it, unlatch from the page | D26 lights both times; the log shows both | |
| 24 | Enter a code while the page is loading in two browsers | No key is lost | |
| 25 | `curl -k https://<address>/api/state` and `curl -k -X POST https://<address>/update` | 401 and 404 | |
| 26 | Change *Relay* to LOW | D26 is on when closed, off for the opening time. Change it back | |
| 27 | Hold BOOT 3 s, release | The LED on the board blinks slowly, then the hotspot opens; it needs the page password and shows no codes. Normal again after 10 min | |
| 28 | Upload a text file, then a damaged copy of the firmware, then the real one | The first two are refused and nothing changes; the third restarts, codes stay | |
| 29 | Turn on MQTT without TLS, then with TLS and the CA certificate | Codes stay and appear in Home Assistant; connected both times; Home Assistant sends its codes | |
| 30 | TLS with another CA certificate | Not connected | |
| 31 | Turn MQTT off | Codes stay and can be changed on the page | |
| 32 | Factory reset on the page, set up again, then with BOOT for 10 s | Everything is gone both times; D26 never lights | |
| 33 | Restart, change settings that restart, update | D26 never lights | |
| 34 | Stop the broker. On the page create a code, edit one that is also on another lock, delete a third. Enter all three | The new and the edited one light D26, the deleted one does not. The page shows *Not in Home Assistant yet* | |
| 35 | Start the broker | Home Assistant shows the same codes for this door within a minute; the other lock is unchanged; the marks on the page are gone | |
| 36 | Stop the broker, delete a code on the page, pull the power at once, start again, start the broker | The code does not work and is gone in Home Assistant | |
| 37 | Look at *free memory* with 50 codes and a connected broker | Note the value; no restarts | |
