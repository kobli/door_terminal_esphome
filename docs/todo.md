# To do and to check

## Terminal

- [x] Home Assistant version: 2026.12.3, newer than the 2026.12.2 its security notice asks for
- [ ] Update `hass_key_manager` in Home Assistant, **then** the firmware. The board has MQTT on, so its codes keep their numbers
- [ ] Commit address: compare with https://github.com/settings/emails before the first push
- [x] Bench test with a wire and LEDs, see [bench-test.md](bench-test.md)
- [ ] Bench test 18: time-limited code without a known time, skipped on the board (covered by the unit tests)
- [ ] Bench test with the real keypad: bouncing, cable, and whether the wires match [wiring.pdf](wiring.pdf). Their order comes
      from the datasheet and notes of 2020
- [x] Real keypad on the 3-4 m cable of door 1 works with the own scanner, see [decisions.md](decisions.md)
- [ ] Keypad again with the latch connected: does switching it cause false or lost keys?
- [ ] Web test `test_system` fails at the factory reset, also before the own scanner. Probably it reads the state before the
      simulated terminal has restarted
- [ ] One key that sticks silences the whole keypad without any sign. Should the terminal notice and raise an alert?
- [ ] Keypad backlight: find its two wires (colours not recorded), confirm the proposed 10 Ω / 1 W at 5 V by measuring
- [ ] Replace the old Home Assistant package with the integration from `hass_key_manager`; its `docs/usage.md` describes how
- [ ] Run the key manager's `check_lock.py` against the real board (the simulator passed)
- [x] Board: pin labels confirmed with the wire test
- [x] Board: the LED is on GPIO2 and works
- [x] Board: 4 MB flash, ESP32-D0WD-V3, CP2102 USB chip. Starts, joins Wi-Fi, sets its clock, appears in Home Assistant
- [x] Board: keypad and latch keep working with the broker and Wi-Fi off
- [ ] Wi-Fi: after a reset the first two attempts can fail with "Authentication Failed"; it connects after about 8 s. Cause
      unknown
- [ ] Clock: known only about 30 s after a reset or power-on, time-limited codes are refused until then. A time server in the
      local network may be faster
- [ ] Board: free memory with 50 codes
- [ ] Wi-Fi at the final position: on the desk the signal was -65 to -85 dBm
- [x] Firmware compiles with ESPHome 2026.12.2, log partition included (52 % of the app space used)

## Web page

- [x] Memory for HTTPS and MQTT over TLS, measured on the board
- [x] Logic and page tested on the computer; the firmware starts on the board and opens its hotspot
- [x] Codes can be managed on the page during an outage and are synced afterwards, tested with the simulator, a real broker and Home
      Assistant
- [ ] Two codes that swap their digits in Home Assistant while the terminal is offline block each other and stay "Rejected". Change
      one of them to other digits first
- [ ] Bench tests 20-37 in [bench-test.md](bench-test.md)
- [x] Factory reset works on the board: settings and log are erased, the setup hotspot opens
- [x] Own board updated to the new firmware and set up through the hotspot
- [x] Firmware update on the web page works on the board; a wrong and a damaged file are still to be tried (bench test 28)
- [ ] MQTT reconnected once while 2 browsers loaded the page all the time. Watch whether it happens in normal use
- [ ] Limit wrong logins? ESPHome's login offers no way to; it would need an own one
- [ ] Ready-made firmware for download, and signed updates from Home Assistant, once there are releases
- [ ] The certificate is for the name only, so the browser also warns about the name when the page is opened by its address
- [ ] Guest codes from `hass_key_manager` use only 1-4. For codes that are not for handles it could allow all digits; locks report
      `guest_keys` already

## Before the real door

- [ ] Checklist in [security.md](security.md)
- [ ] Latch: voltage, current, how long it may stay powered, locked or open without power
- [ ] Keypad: plain matrix, backlight voltage and current, cable length
- [ ] Backup supply sized for the latch

## Lock Code Manager

Less important now that `hass_key_manager` exists.

- [ ] Can it send end dates to the device, and would its maintainers accept that?
- [ ] How does it handle two setups sharing one lock?
- [ ] Does it work with our messages? So far only its source was read

## BLE handles

- [ ] Is there a command to read or list slots?
- [ ] Number of slots: write different test codes to e.g. 1, 10, 20, 50 and 100 and try them, with the door open. Check that
      slot 1 still works. "Erase until error" does not work, the handle reports no errors
- [ ] Does numbering start at 0? Are any slots special (admin)?
- [ ] Does a factory reset clear all codes?
- [ ] Can the clock be set, and how much does it drift?
- [ ] Access log: how many records, does it show the slot, does reading delete them?
- [ ] Which code lengths work? Does it check the most recent digits? Does it have a lockout?
