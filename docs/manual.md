# User manual

The terminal opens a door with codes typed on a keypad. You manage it on its own web page or in Home Assistant.

## 1. Install

1. Wire the board: [hardware.md](hardware.md). The web page shows the same pins under *Installation*. Test with LEDs first; do
   not connect a latch yet.
2. Connect the board with a USB cable and write the firmware file to it:

   ```sh
   dev/flash.sh /dev/ttyUSB0 door-terminal.factory.bin
   ```

   Where the file comes from: [development.md](development.md).

## 2. First setup

Do this right after flashing: until then, everybody nearby who knows the public password below can set the terminal up.

1. On a phone or computer, join the Wi-Fi `door-terminal-…`. Password: `door-terminal`.
2. The page opens by itself. If not, open `http://192.168.4.1`. Stay connected if the phone complains about missing internet.
3. Fill in the form:

   | Field | Meaning |
   |---|---|
   | Name of the terminal | E.g. `Front door`. Its address is made from it and shown below: `https://front-door.local` |
   | Password for this page | At least 10 characters. Keep it safe |
   | Wi-Fi | Your network, 2.4 GHz |
   | Relay | Does the relay module switch on HIGH or on LOW? See its description. The latch does nothing until you choose |
   | Home Assistant (MQTT) | Can stay off and be turned on later, see section 6 |

4. *Save and restart*. Join your own Wi-Fi again and, after about a minute, open the address from the form.
5. **The browser warns about the certificate.** That is expected: the terminal made it itself. Accept it once per browser.
6. Log in as `admin` with your password.

If the page does not appear, the Wi-Fi password was probably wrong. The hotspot opens again after about two minutes, now with
**your** password.

## 3. Everyday use

**Keypad:** type the code and press `#`. `*` clears. After 10 seconds without a key you start over.
After 5 wrong codes the keypad stops reacting for a minute, then for longer. Too many wrong guest codes pause all guest codes;
resident codes keep working. *Resume guest codes* on the page ends the pause.

**Codes:**

| | Guest | Resident |
|---|---|---|
| Digits | 0-9, at least 4, 5 suggested | 0-9, at least 4, 6 suggested |
| End | Suggested: tomorrow 10:00 | None |

Longer codes are safer, above all for residents: wrong guesses never pause their codes.

You can limit the time and the number of uses. The end is a number of days, counted from the day in *Valid from* or from
today, and a time. Without days the code has no end. Times are those of the terminal, also when you look from abroad.

**Unlatch** opens the door from the page. **Log** shows who came and what was refused; typed digits are never recorded.
**Settings** holds the opening time, suggested lengths of new codes, lockout and backlight.

**Language:** the page follows the browser. Choose Czech or English at the top; each browser remembers its own choice.

## 4. BOOT button

Watch the LED on the board, next to the button, and **release** the button in time:

| Hold | LED | On release |
|---|---|---|
| 3 to 10 s | Blinks slowly | The setup hotspot opens for 10 minutes, with your page password. Codes stay |
| Over 10 s | Blinks fast | Factory reset: everything is deleted, the setup starts again |

Without the button, the LED shows the state:

| LED | Meaning |
|---|---|
| Dark | All is well |
| One flash every 2 s | The setup hotspot is open |
| Two flashes every 2 s | No Wi-Fi; the keypad works anyway |
| Steady | Restarting |

EN only restarts the board. *Factory reset* is also on the page, under *System*.

## 5. Update

*System > Update the firmware*, choose `door-terminal.ota.bin`. Codes and settings stay. A damaged or wrong file is refused. If
the new firmware does not run for a minute, the previous one returns at the next start.

**From outside:** connect to your home with a VPN and open the page by its IP address, because `.local` names usually do not
work there. The address is shown under *System*; give the terminal a fixed one in your router. Never make the terminal itself
reachable from the internet.

## 6. With Home Assistant

Turn on *Use Home Assistant (MQTT)* under *System* and enter the broker. Use TLS with the broker's CA certificate: without it,
everybody in your network can read the codes.

- *Name in MQTT* makes the topic, e.g. `smartlock/front_door`. It is suggested once and then stays, also when you rename the
  terminal. With another one Home Assistant shows a new device; remove the old one there with *Forget*.
- Codes can then be managed in Home Assistant with `hass_key_manager` **and** on the page, also while the broker or Home Assistant is
  down. Guest codes made in Home Assistant use only the digits 1-4, so that they also work on door handles.
- **What you change on the page applies only to this door.** Home Assistant takes it over when it is connected; until then the page
  shows *Not in Home Assistant yet*. If the code also works on other doors, they keep the previous version, and Home Assistant
  shows two codes from then on.
- If the same code was changed in both places, this door uses the version from the page. A deletion always wins.
- *Conflict* in Home Assistant means that a code from the page has the same digits as another code for this door. Change or delete
  one of them there.
- **Turning it on keeps the codes** and sends them to Home Assistant, digits included. Codes that Home Assistant has for this door are
  added.
- Turning it off keeps the codes too. Changes made in the meantime are sent when you turn it on again.
- Update `hass_key_manager` before the terminal. An old one shows changes from the page as unknown codes or *Rejected*.

## What if …

| Problem | Solution |
|---|---|
| Page password forgotten | Factory reset with the BOOT button |
| New router or Wi-Fi password | Hold BOOT for 3 s, join the hotspot with your page password, change the Wi-Fi |
| Page not found | Use the IP address; look it up in your router. The keypad works without a network |
| "The time is not known yet" | The terminal needs the internet to learn the time. Codes without a time limit work anyway |
| Codes accepted, door stays shut | *Relay* set to the wrong type, or the wiring |
| Door open all the time | *Relay* set to the wrong type. Disconnect the latch and change it |
| Update failed or terminal dead | Write the firmware over USB; codes and settings stay |
| Terminal renamed, page not found | It has a new address, shown when you saved the name. The browser warns about the certificate once more |
