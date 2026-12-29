# Requirements

## Terminal

- Stores codes with a name, start, end and number of uses; decides without any connection.
- Knows the date, time and timezone (NTP). Without a known time, permanent codes work and time-limited ones are refused.
- Logs valid, invalid and expired codes. Keeps the log until Home Assistant has downloaded it; when full, overwrites the
  oldest records.
- Drives a latch output for a configurable time, on a valid code or on command from Home Assistant.
- 3x4 matrix keypad: `#` confirms, `*` clears.
- Keypad backlight: on at night (configurable times), short inversion on a key press, unlatch and wrong code.
- During a lockout the keypad does not react to keys at all.
- Wi-Fi and over-the-air updates.
- Every terminal has its own settings, stored on it. The timezone is set in its ESPHome configuration.

## Codes

| | Resident | Guest |
|---|---|---|
| Doors | Front door | Front door and rooms |
| Digits | 0-9 | 1-4, the only keys on the door handles |
| Length | 6 or more (configurable) | 5 (configurable), the same for all guest codes |
| End date | Optional | Expected; Home Assistant warns if missing |

One code can be used on any number of terminals and handles.

## Home Assistant

- Create, change, delete and show codes for several devices at once, with a status for each device.
- Changes for a device that is offline are delivered when it returns.
- Keeps the access log permanently. Alerts on lockouts and, optionally, on every invalid code.

## Not in scope

- Mounting, the door itself, and the choice of latch. The controller is assumed to be indoors, with only the keypad and
  its cable reachable from outside.
- Encryption of the codes stored on the terminal.
