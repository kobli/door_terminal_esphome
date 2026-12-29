# Decisions

| Decision | Reason |
|---|---|
| ESP32 (Hadex M432F, ESP-WROOM-32) | Has Wi-Fi and enough pins, already available |
| ESPHome with an own component | Wi-Fi, OTA, time, keypad and PWM are ready-made; only the door logic is ours |
| Logic in plain C++, separate from ESPHome | Tested on a PC, including power cuts; the simulator runs the same code as the device |
| MQTT | One protocol for terminals and handles, usable outside Home Assistant |
| Zigbee2MQTT-like messages with extra fields | Costs little and keeps Lock Code Manager possible |
| One number per code for the whole installation, assigned by Home Assistant | Numbering per device or per group leads to collisions |
| "Create" and "replace" are different commands | A mistake gives an error instead of overwriting somebody's code |
| Settings and entities come from our own protocol, not from ESPHome entities | Handles and simulated devices look the same in Home Assistant |
| Codes are stored readable and can be read back | Home Assistant can rebuild its list. Hashing hardly protects codes this short; flash encryption changes the chip permanently |
| Digits only on request, never retained | Otherwise everyone who can read the broker later would see them |
| Digits of wrong codes are not logged | Typos are nearly correct codes, or somebody's code for another door |
| Separate limit for guest codes | 1,024 possible guest codes could all be tried within a day at 5 tries per 5 minutes |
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
