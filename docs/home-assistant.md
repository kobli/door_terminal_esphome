# Home Assistant

Needs the MQTT integration. Tested with Home Assistant 2026.12.3.

## Installation

1. Copy `homeassistant/packages/smartlock.yaml` to `/config/packages/` and `homeassistant/smartlock/smartlock.py` to
   `/config/smartlock/`.
2. Enable packages in `configuration.yaml`, if they are not yet:

   ```yaml
   homeassistant:
     packages: !include_dir_named packages
   ```

3. Restart Home Assistant. Terminals appear under *Settings > Devices > MQTT* on their own.
4. Optional: create a dashboard and paste `homeassistant/dashboards/smartlock.yaml` into its raw configuration editor.

## Use

Run the scripts from the dashboard, from *Settings > Automations & scenes > Scripts*, or from automations.

| Script | Purpose |
|---|---|
| `smartlock_save_code` | New code, or change one by giving its number. Without digits it picks random ones and shows them |
| `smartlock_delete_code` | Delete a code on all its devices |
| `smartlock_show_code` | Show the digits |
| `smartlock_import_codes` | Read codes from a device that Home Assistant does not know |
| `smartlock_forget_device` | Forget a device that was removed |

Codes show a status for each device: *stored*, *rejected* with a reason, *pending* (device offline) or *deleting*.

Changing a code replaces all its fields, so fill in the dates again. Digits left empty stay the same.

`sensor.smart_lock_codes` and `sensor.smart_lock_log` hold the data for own dashboards. They never contain digits.

## Alerts

Lockouts and paused guest codes create a notification in Home Assistant. For a message on a phone, react to the event:

```yaml
triggers:
  - trigger: event
    event_type: smartlock_alert
actions:
  - action: notify.mobile_app_your_phone
    data:
      message: "Door {{ trigger.event.data.device }}: {{ trigger.event.data.kind }}"
```

Turn on `input_boolean.smartlock_alert_invalid` to be alerted on every wrong code.

## Data

Everything is in `/config/smartlock/smartlock.db` (SQLite): the wanted codes **including digits** and the permanent access
log. It is part of Home Assistant backups, so protect those. The log contains names; delete old records if you do not need
them:

```sql
DELETE FROM log WHERE received < unixepoch('now', '-1 year');
```
