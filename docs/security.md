# Security

## Before connecting a real latch

- [ ] **Setup finished right after flashing,** with a long page password. Whoever knows it can open the door, read all codes and
      replace the firmware.
- [ ] **Relay type tested with an LED** before the latch is connected.
- [ ] **The terminal is not reachable from the internet.** Use a VPN.

Only with MQTT:

- [ ] **Broker with TLS.** Codes and unlatch commands cross the network. Turn on TLS on the page and paste the CA certificate,
      and use TLS in Home Assistant's MQTT integration too.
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

Always:

- [ ] Test codes deleted, real ones created.
- [ ] Relay stays off during start, reset and update (measured).
- [ ] Another way in (key) if the electronics fail.
- [ ] Home Assistant itself is up to date and protected; it can open the door.

Until then, use test codes only.

## What protects what

| Threat | Protection | What remains |
|---|---|---|
| Guessing at the keypad | Lockout, guest limit, alerts | 10 guesses a day. About 0.01 % per day for each guest code with random digits 0-9, but 1 % for those with only 1-4, as Home Assistant makes them. With 4 digits it is 0.1 % and 4 %. **Resident codes have no daily limit,** only the lockout: about 1,440 guesses a day, so 14 % per day with 4 digits, and less than a day if they are only 1-4. Give residents at least 6 digits |
| Blocking the keypad on purpose | Lockout is at most 5 min; guest pause does not affect residents | Guests can be blocked until you resume their codes |
| Opening the keypad outside | Only keypad wires are there, the relay is indoors | |
| Somebody else sets up a new terminal | Nothing works before the setup | The hotspot password is public. Set it up at once; if somebody was faster, reset it |
| Reading along during the setup | The hotspot is encrypted | Its password is public before the first setup, so somebody nearby could record the Wi-Fi password |
| Jamming the Wi-Fi to get the hotspot | It opens only with the button once the Wi-Fi has worked | |
| Pretending to be the terminal's page | The login does not send the password itself | The certificate is self-made, so browsers cannot tell. A warning that comes back for the same address is a reason to stop |
| Guessing the page password | Long password, only in the home network | Wrong logins are not limited |
| Other websites sending commands | Origin check, tested | |
| Bad or foreign firmware | Login, checks, return to the old one | It is not signed: whoever has the password can install anything |
| The BOOT button | It is indoors with the board | Whoever reaches it can delete everything, but not open the door |
| Watching somebody enter a code | End dates, number of uses | |
| Reading along on the network | HTTPS for the page, TLS for MQTT | MQTT without TLS can be read |
| Stolen terminal or backup | | Codes, page, Wi-Fi and MQTT passwords are stored readable. Change them all |
| False time from the network | | NTP is not authenticated. A false time can revive an expired code. Delete old codes |
| Page password or broker login of the terminal in wrong hands | A change on the page applies only to this door, never to others | Home Assistant takes over codes from the terminal, digits and names included. Everything about this door is open to them |
| Old retained commands | Removed on connecting, unlatch ignored for 3 s | |

Door handles that check after every key press can be opened with 1,028 key presses in a row (5 digits). This is accepted for
rooms.

## Digits in logs

ESPHome's keypad component writes every key to its debug log, and its Wi-Fi component the password of the hotspot. The
configuration sets both to `INFO` and turns off logging over MQTT; the component refuses to build otherwise. Do not raise the
log level for a terminal in use.
