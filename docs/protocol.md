# MQTT protocol of the terminal

The terminal implements **version 1** of the protocol defined in `hass_key_manager`, `docs/protocol.md`. This page describes
only what is specific to the terminal. Changes to the protocol start there.

## Settings

| Key | Default | Range |
|---|---|---|
| `unlatch_seconds` | 5 | 1-30 |
| `remote_unlatch` | true | |
| `lockout_enabled` | true | |
| `lockout_failures` | 5 | 1-50 |
| `lockout_seconds` (doubles each time) | 60 | 1-3600 |
| `lockout_max_seconds` | 300 | 1-86400 |
| `guest_limit_enabled` | true | |
| `guest_limit_failures` | 10 | 1-100 |
| `guest_limit_hours` | 24 | 1-168 |
| `guest_length` | 5 | 4-12 |
| `resident_min_length` | 6 | 4-12 |
| `backlight_on`, `backlight_off` | "20:00", "07:00" | local time |
| `backlight_brightness` | 100 | 1-100 % |
| `flash_key_ms` | 100 | 0-5000 |
| `flash_unlatch_ms` | 1000 | 0-30000 |
| `flash_wrong_ms` | 300 | 0-30000 |

The terminal reports `min_length` 4, so codes of both types may have 4-12 digits; `guest_length` and `resident_min_length` are only
the lengths suggested for new codes. Without an Enter key (`enter_key` false) all codes must have exactly `guest_length` digits.

Failures are forgotten after a correct code or an hour without failures. Guest failures count for the whole period.

A terminal whose relay type is not chosen yet answers `not_set_up` to `UNLOCK`.

## Codes changed on the page

The terminal supports `local_change`, `deleted` and `replaces`. It remembers up to 100 changes; then deleting fails on the page with
`too_many_changes`, but deletions of codes that never got a final number are dropped before that. Changes are also remembered while
MQTT is off. `replaces` together with a `user` that belongs to another code gives `id_in_use`.

## Log

Records caused by the web page have the source `web`. A command that only confirms a change or gives a code another number is not
logged.

Unconfirmed batches are repeated after 30 s, then at growing intervals up to 10 min.

## Home Assistant discovery

On connecting, the terminal publishes one retained discovery message to `homeassistant/device/<device>/config`. It creates the
lock, the *Access* event, problem sensors, the button *Resume guest codes* and an entity for each setting. The terminal works
in Home Assistant with these alone; only code management needs the key manager.

## Lock Code Manager

After a code was used, the device topic also carries (not retained)
`{"state":"UNLOCK","action":"keypad_unlock","action_source_name":"keypad","action_user":7}`. Together with the discovery
identifier `zigbee2mqtt_<device>` this is what Lock Code Manager expects. **Not tested yet.**
