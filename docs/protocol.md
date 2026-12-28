# MQTT protocol, version 1

A device uses the topic `smartlock/<device>`. Payloads are JSON, times are seconds since 1970 in UTC, and QoS is 1.
The format follows Zigbee2MQTT locks and adds optional fields.

| Topic | Direction | Retained | Content |
|---|---|---|---|
| `…` | from device | state only | `{"state":"LOCK"}`; also uses of codes and codes that were asked for |
| `…/set` | to device | **never** | Commands |
| `…/get` | to device | **never** | Requests |
| `…/result` | from device | no | Answer to every command |
| `…/status` | from device | yes | `online` / `offline` (plain text) |
| `…/info` | from device | yes | Protocol version and capabilities |
| `…/codes` | from device | yes | All codes, without digits |
| `…/settings` | from device | yes | All settings |
| `…/state` | from device | yes | `locked_out`, `guest_paused`, `clock_valid`, `log_ok` |
| `…/event` | from device | no | Each log record as it happens; may be missed |
| `…/log` | from device | no | Log records in batches; repeated until confirmed |

## Commands (`/set`)

One command per message. An optional `request_id` is returned in the answer:
`{"request_id":"a1","command":"pin_code","id":7,"ok":false,"error":"duplicate_pin"}`

### Codes

```json
{"request_id":"a1","pin_code":{"user":7,"user_enabled":true,"pin_code":"12341","mode":"create",
 "name":"Anna","type":"guest","valid_from":0,"valid_until":1900000000,"max_uses":0}}
```

- `user` is the number of the code, unique in the whole installation. `pin_code` must be a string.
- `mode`: `create` fails if the number is in use with other digits; `replace` (default) overwrites the whole code.
- Without `type`, a code that looks like a guest code becomes one.
- `valid_until` is the first second when the code no longer works. 0 or missing means no limit, also for the others.
- Delete: `{"pin_code":{"user":7,"user_enabled":false,"pin_code":null}}`. Deleting a missing code succeeds.
- The use count is kept while the digits stay the same.

Errors: `bad_id`, `bad_pin`, `pin_missing`, `bad_length`, `key_not_available`, `not_a_guest_code`, `bad_type`, `bad_mode`,
`bad_value`, `bad_validity`, `name_too_long`, `duplicate_pin`, `id_in_use`, `full`, `storage_error`.

### Others

| Command | Meaning |
|---|---|
| `{"state":"UNLOCK"}` | Unlatch once. `{"state":"LOCK"}` ends it early. Errors: `remote_unlatch_disabled`, `just_connected` |
| `{"settings":{"unlatch_seconds":5}}` | Change one or more settings, all or none. Errors: `unknown_setting`, `bad_value` |
| `{"resume_guests":true}` | Accept guest codes again |
| `{"log_ack":120,"log_id":99}` | Records up to 120 are stored. Errors: `wrong_log_id`, `bad_value` |

Anything else gives `unknown_command` or `bad_json`.

## Requests (`/get`)

| Request | Answer |
|---|---|
| `{"pin_code":{"user":7}}` | `{"state":"LOCK","users":{"7":{"status":"enabled","pin_code":"12341"}}}` on the device topic. `available` means unused |
| `{"codes":true}` | `/codes` again |
| `{"log":{}}` | Unconfirmed log records now |
| `{"log":{"from":1}}` | Log records from number 1, even if confirmed before |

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

Failures are forgotten after a correct code or an hour without failures. Guest failures count for the whole period.

## Log

```json
{"log_id":99,"from":101,"to":120,"lost":0,"records":[
  {"event_type":"accepted","seq":101,"time":1800000000,"source":"keypad","id":7,"name":"Anna","type":"guest","length":5}]}
```

- Store the records, then confirm `to` together with `log_id`. The next batch follows at once. Without confirmation the
  batch is repeated after 30 s, then at growing intervals up to 10 min. Records can therefore arrive twice.
- `(device, log_id, seq)` identifies a record. `log_id` changes when the device's log starts over.
- `lost` records before `from` were overwritten before they were confirmed.
- `time` 0 means the clock was not set.

Events: `boot`, `accepted`, `invalid`, `expired`, `not_yet_valid`, `disabled`, `used_up`, `clock_unknown`, `guest_blocked`,
`lockout`, `guest_paused`, `guest_resumed`, `remote_unlatch`, `code_saved`, `code_deleted`.

## Lock Code Manager

After a code was used, the device topic also carries (not retained)
`{"state":"UNLOCK","action":"keypad_unlock","action_source_name":"keypad","action_user":7}`. Together with the discovery
identifier `zigbee2mqtt_<device>` this is what Lock Code Manager expects. **Not tested yet.**

## Capabilities (`/info`)

`keys`, `guest_keys`, `enter_key`, `max_codes`, `max_length`, `max_name_bytes`, `validity`, `max_uses`, `log`,
`unlatch_duration`, `read_back`. Devices that cannot do something, such as a handle that cannot read its codes back, set it
to false.
