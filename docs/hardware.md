# Hardware

## Pins

All pins can be changed at the top of `esphome/door-terminal.yaml`.

| Function | GPIO | Usual board label |
|---|---|---|
| Keypad rows 1-4 | 16, 17, 18, 19 | RX2, TX2, D18, D19 |
| Keypad columns 1-3 | 21, 22, 23 | D21, D22, D23 |
| Latch relay | 26 | D26 |
| Backlight (PWM) | 27 | D27 |
| Reserved: exit button, door contact | 32, 33 | D32, D33 |

Avoid: 6-11 (flash), 1 and 3 (USB, RX0/TX0), 0, 2, 5, 12 and 15 (affect booting), 34-39 (input only, no pull-ups).

## Testing

Breadboard wiring and a test checklist: [bench-test.md](bench-test.md). The first tests need only the board and a piece of
wire: connecting a row pin with a column pin is a key press.

## Shopping list

**Bench test:** 3x4 matrix keypad, breadboard, jumper wires that fit the keypad, 2 LEDs, 2 resistors 330 Ω.

**Installation:**

- Weatherproof 3x4 keypad with backlight. It must be a **plain matrix**: 7 wires for rows and columns, separate ones for the
  backlight. Keypads with Wiegand output or their own access control do not work.
- Relay module that switches reliably with a 3.3 V signal.
- Logic-level N-channel MOSFET for the backlight, with a 100 Ω gate resistor.
- Two 10 kΩ resistors from D26 and D27 to GND. They keep latch and backlight off while the board starts.
- Flyback diode across a DC latch (1N4007), at the latch.
- ESD protection for the keypad cable (TVS diode array), and 4.7 kΩ pull-ups from the columns to 3.3 V if the cable is
  longer than about a metre.
- 12 V supply with battery backup, sized for the latch, and a 12→5 V converter for the board.

A relay module that switches on a LOW signal needs `inverted: true` on the latch pin and a pull-**up** instead of the
pull-down. Check with a multimeter that the relay stays off while the board starts, before connecting the latch.

## Power failure

The board has no battery for its clock. After a power cut without internet, time-limited codes are refused until the time is
known again. The backup supply solves this and keeps the latch working. A clock module (DS3231) is an alternative that only
covers the clock.
