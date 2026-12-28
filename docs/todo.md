# To do and to check

## Terminal

- [ ] Home Assistant version: its site shows a critical security notice to update to 2026.12.2 or later
- [ ] Commit address: compare with https://github.com/settings/emails before the first push
- [ ] Bench test: all points in [bench-test.md](bench-test.md)
- [ ] Install the Home Assistant package ([home-assistant.md](home-assistant.md)); needed from bench test 8 on
- [ ] Board: is there an LED, and on which pin; labels confirmed with the wire test
- [x] Board: 4 MB flash, ESP32-D0WD-V3, CP2102 USB chip. Starts, joins Wi-Fi, sets its clock, appears in Home Assistant
- [ ] Board: keypad and latch keep working with the broker and Wi-Fi off
- [ ] Board: free memory with 50 codes
- [ ] Wi-Fi at the final position: on the desk the signal was only -77 to -85 dBm
- [x] Firmware compiles with ESPHome 2026.12.2, log partition included (52 % of the app space used)

## Before the real door

- [ ] Checklist in [security.md](security.md)
- [ ] Latch: voltage, current, how long it may stay powered, locked or open without power
- [ ] Keypad: plain matrix, backlight voltage and current, cable length
- [ ] Backup supply sized for the latch

## Lock Code Manager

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
