# Security

## Before connecting a real latch

- [ ] **Broker with TLS.** Codes and unlatch commands cross the network. Set `port: 8883` and `certificate_authority` under
      `mqtt:` in the ESPHome configuration, and use TLS in Home Assistant's MQTT integration too.
- [ ] **A separate login for every device,** no anonymous access.
- [ ] **Topic rules on the broker,** so that only Home Assistant can send commands. Example for Mosquitto:

      ```
      user homeassistant
      topic readwrite #

      user front-door
      topic write smartlock/front-door/#
      topic read smartlock/front-door/set
      topic read smartlock/front-door/get
      topic write homeassistant/#
      ```

- [ ] **Random OTA password.** Whoever can update the firmware controls the door.
- [ ] Test codes deleted, real ones created.
- [ ] Relay stays off during start, reset and update (measured).
- [ ] Another way in (key) if the electronics fail.
- [ ] Home Assistant itself is up to date and protected; it can open the door.

Until then, use test codes only: everybody with access to the broker can read codes and send an unlatch command.

## What protects what

| Threat | Protection | What remains |
|---|---|---|
| Guessing at the keypad | Lockout, guest limit, alerts | 10 guesses a day at 1,024 guest codes: about 1 % per day for each active guest code |
| Blocking the keypad on purpose | Lockout is at most 5 min; guest pause does not affect residents | Guests can be blocked until you resume their codes |
| Opening the keypad outside | Only keypad wires are there, the relay is indoors | |
| Watching somebody enter a code | End dates, number of uses | |
| Reading along on the network | TLS | None without it |
| Stolen terminal or backup | | Codes are stored readable. Delete them and create new ones |
| False time from the network | | NTP is not authenticated. A false time can revive an expired code. Use the router as time server (`servers:` under `sntp`) and delete old codes |
| Old retained commands | Removed on connecting, unlatch ignored for 3 s | |

Door handles that check after every key press can be opened with 1,028 key presses in a row (5 digits). This is accepted for
rooms.

## Digits in logs

ESPHome's keypad component writes every key to its debug log. The configuration sets it to `INFO` and turns off logging over
MQTT; the component refuses to build otherwise. Do not raise the log level for a terminal in use.
