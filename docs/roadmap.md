# Roadmap

1. Test on the real board: wire, then keypad and LEDs, then update over the air.
2. Go through [security.md](security.md), then connect the latch.
3. Bridge for the BLE door handles.
4. Decide on Lock Code Manager or an own integration.
5. Later: weekly schedules, exit button, door contact, duress code.

## BLE door handles

Closed-source handles with keys 1-4 and a reverse-engineered protocol. Known so far:

- Codes are written and deleted by slot. Writing to a used slot overwrites it without a warning.
- The handle stores end dates and an access log.
- The only confirmation is the Bluetooth write response. We assume it means "stored"; the handle cannot refuse a code.
- It checks the code after every key press. The manufacturer's app does not show codes created through the protocol.

Plan for the bridge:

- It speaks [our protocol](protocol.md) and is the only one managing a handle. The app is no longer used.
- It keeps a table of code number and slot, with a backup: without it nobody knows which slot to delete.
- It checks digits, length, slot and dates itself before writing.
- It reports `read_back: false`, `unlatch_duration: false` and sets the handle's clock regularly, if possible.
- When a handle is taken over, all slots are cleared once. Otherwise old app codes keep working unseen.
