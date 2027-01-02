# Decisions

| Decision | Reason |
|---|---|
| ESP32 (Hadex M432F, ESP-WROOM-32) | Has Wi-Fi and enough pins, already available |
| ESPHome with an own component | Wi-Fi, time, MQTT and PWM are ready-made; only the door logic is ours |
| Own keypad scanner instead of ESPHome's `matrix_keypad` | That one reads the columns right after switching a row, with no setting to wait. With 3-4 m of cable only key 7 worked reliably; the probable cause is crosstalk in the twisted pairs, not measured. Ours waits 100 µs, never drives a row HIGH and never logs keys |
| The keypad works without extra pull-up resistors | Wanted by the owner; another program read the same keypad and cable without them |
| Logic in plain C++, separate from ESPHome | Tested on a PC, including power cuts; the simulator runs the same code as the device |
| Own web page, not ESPHome's `web_server` | That one shows ESPHome entities; codes and settings are not entities |
| No `captive_portal` and no ESPHome updates | The portal adds an unprotected firmware upload and Wi-Fi form and forbids HTTPS. The page has its own update behind the login |
| HTTPS only, with a certificate made on the terminal | Over HTTP everybody in the Wi-Fi could read codes. Without a certificate there is no page, rather than an open one |
| HTTP in the setup hotspot | Phones open the page by themselves only over HTTP. The hotspot has a password, and no codes are shown there |
| One firmware for everybody, everything personal on the page | No configuration file to prepare, no passwords in the firmware |
| One name for people; the network address is made from it | Fewer fields. Host names allow no spaces, accents or underscores |
| The name in MQTT is stored separately | Renaming the terminal must not make a new device in Home Assistant. MQTT also allows underscores |
| Form for codes as in `hass_key_manager`: days and time instead of a date | The same everywhere, and faster for guests |
| The language is chosen per browser, not per terminal | Everybody in the house can use their own |
| Pins are fixed in the firmware | A wrong pin chosen on a page could drive the latch or stop the board from starting |
| The latch pin is not touched before the relay type is chosen | A wrong guess holds the door open. The keypad is off as well, or a one-time code would be used up for nothing |
| The hotspot never opens by itself once the Wi-Fi has worked | Otherwise jamming the Wi-Fi would open a way in |
| The BOOT button acts on release | One can see by the LED on the board what will happen, and a stuck button does nothing |
| **The terminal is a standalone unit. Home Assistant can control it and shows its state** | Wanted by the owner. A door must stay manageable when the broker or Home Assistant is down |
| Codes can always be managed on the page, also with MQTT | Follows from that. Replaces "only one manager" |
| A change on the page never affects other doors | The terminal knows only its own door. If a code is also on others, Home Assistant splits it |
| The terminal remembers every change on the page until Home Assistant confirms it, and refuses commands that do not know about it | After an outage Home Assistant first sends what waited, before it has read what changed here |
| Deletions are remembered by number and name | Digits could have changed, and must not be in retained messages. The name guards against a restored database that gives a number twice |
| Changes are remembered as a state per code, not as a history | Every step can be repeated, so lost messages and power cuts do no harm |
| Codes made on the page get temporary numbers from 2147483648 on | Two terminals and Home Assistant would otherwise use the same numbers |
| Turning MQTT on keeps the codes and sends them to Home Assistant | It is the same as the end of a long outage. Replaces the deletion of all codes |
| When the list of changes is full, deletions of codes that never got a final number are dropped first | With MQTT but without the key manager nobody ever confirms, and the page must keep working |
| Wi-Fi is started by our component | ESPHome otherwise uses a login that older firmware stored, and the setup hotspot would not open |
| MQTT with or without TLS through a linker wrap | ESPHome decides this when it is compiled. If the wrap ever fails, the connection uses TLS |
| Low priority for the web server | Setting up a secure connection blocked the keypad for up to 0.5 s |
| A new firmware must run for a minute, otherwise the old one returns | Updates are also done from far away |
| MQTT | One protocol for terminals and handles, usable outside Home Assistant |
| Zigbee2MQTT-like messages with extra fields | Costs little and keeps Lock Code Manager possible |
| One number per code for the whole installation, assigned by Home Assistant | Numbering per device or per group leads to collisions |
| "Create" and "replace" are different commands | A mistake gives an error instead of overwriting somebody's code |
| Settings and entities come from our own protocol, not from ESPHome entities | Handles and simulated devices look the same in Home Assistant |
| Page password is stored readable | Digest login needs it, and it is also the password of the hotspot. The codes next to it are readable anyway |
| Codes are stored readable and can be read back | Home Assistant can rebuild its list. Hashing hardly protects codes this short; flash encryption changes the chip permanently |
| Digits only on request, never retained | Otherwise everyone who can read the broker later would see them |
| Digits of wrong codes are not logged | Typos are nearly correct codes, or somebody's code for another door |
| Guest codes on the terminal may use all digits | The limit to 1-4 belongs to the door handles, not to the terminal. 100,000 possible codes instead of 1,024 |
| Codes need only 4 digits; the length settings are suggestions | Wanted by the owner. `#` ends the entry, so no common length is needed. The suggestions stay at 5 and 6, because short codes are easier to guess, see [security.md](security.md) |
| Separate limit for guest codes | Codes that also work on handles have only 1,024 possibilities; all could be tried within a day at 5 tries per 5 minutes |
| Pausing guest codes leaves resident codes working | Somebody typing nonsense must not lock residents out for a day |
| A success does not reset the guest limit | Otherwise every resident coming home would give an attacker new attempts |
| Lockout and guest pause survive a reboot | Cutting the power must not help |
| Keys are ignored during a lockout, without a backlight signal | Blinking suggests that the keypad accepts codes. Nothing typed then is kept for later |
| Use is counted before the door opens | A power cut must not make a one-time code reusable |
| Latch has its own hardware timer | The main loop can be blocked for seconds by the network |
| Unlatch commands are ignored for 3 s after connecting, and retained commands are removed | A forgotten retained message would open the door on every reconnect |
| Log records are confirmed by Home Assistant after they are saved | "Sent" is not "stored": the broker may be up while Home Assistant is down |
| Log carries a random log ID | After an erase, numbering starts at 1 again and must not be mistaken for old records |
| Code management is a separate project, `hass_key_manager` | It serves other locks too. The two share only MQTT messages |
| The key manager defines the protocol, the terminal implements it | One manager, several kinds of locks |
| Tests do not need the key manager | Each project can be built and tested alone. Its `check_lock.py` is run by hand after protocol changes |

## Open

- **Lock Code Manager:** only if end dates reach the device. Today it deletes a code when it ends, so with Home Assistant
  down the code keeps working. How two of its setups share one lock is not checked either.
