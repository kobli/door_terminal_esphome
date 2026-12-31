# Requirements

## Terminal

- Stores codes with a name, start, end and number of uses; decides without any connection.
- Knows the date, time and timezone (NTP). Without a known time, permanent codes work and time-limited ones are refused.
- Logs valid, invalid and expired codes. Keeps the log until Home Assistant has downloaded it; when full, overwrites the
  oldest records.
- Drives a latch output for a configurable time, on a valid code or on command from the web page or Home Assistant.
- 3x4 matrix keypad: `#` confirms, `*` clears.
- Keypad backlight: on at night (configurable times), short inversion on a key press, unlatch and wrong code.
- During a lockout the keypad does not react to keys at all.
- Wi-Fi and over-the-air updates.
- Every terminal has its own settings, stored on it.

## Web page

- Works without Home Assistant: codes, log, unlatching, settings, network, updates, installation note. English and Czech.
- A new terminal opens a hotspot with the setup form, then joins the Wi-Fi on its own.
- Factory reset on the page and with the BOOT button; the button also opens the hotspot again.
- The page always manages the codes of its door, with or without MQTT. With MQTT, changes are synced with Home Assistant, also after an
  outage.

## Codes

| | Resident | Guest |
|---|---|---|
| Doors | Front door | Front door and rooms |
| Digits | 0-9 | 0-9; for door handles only 1-4, they have no other keys |
| Length | 4 or more, 6 suggested (configurable) | 4 or more, 5 suggested (configurable) |
| End date | Optional | Expected; Home Assistant warns if missing |

One code can be used on any number of terminals and handles.

## Home Assistant

Optional. Codes of several doors, the permanent log and alerts belong to `hass_key_manager`. The terminal itself appears in
Home Assistant through MQTT discovery, with its lock, settings, state and the latest access.

## Not in scope

- Mounting, the door itself, and the choice of latch. The controller is assumed to be indoors, with only the keypad and
  its cable reachable from outside.
- Encryption of the codes stored on the terminal.
