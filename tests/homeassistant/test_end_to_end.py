"""End-to-end test: Home Assistant package + broker + simulated terminal and handle.

Needs a fresh test environment (see docs/development.md). Takes about a minute.
"""

import json
from pathlib import Path
import subprocess
import time
import unittest

import ha_client as ha
import paho.mqtt.client as mqtt
import yaml

FRONT, ROOM = "front-door", "room-1"


class EndToEnd(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ha.wait_ready()
        cls.token = ha.onboard()
        ha.add_mqtt(cls.token, "smartlock-mqtt")
        cls.latch, cls.events = {FRONT: [], ROOM: []}, []
        cls.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        cls.client.on_connect = lambda c, *_: c.subscribe([("sim/+/latch", 1), ("smartlock/+/event", 1)])
        cls.client.on_message = cls.on_message
        cls.client.connect("127.0.0.1", 18830)
        cls.client.loop_start()
        cls.until(lambda: cls.state("lock.front_door") == "locked" and cls.state("lock.room_1") == "locked")
        registry = ha.websocket(cls.token, {"type": "config/device_registry/list"})[0]
        cls.device_ids = {i[1].removeprefix("zigbee2mqtt_"): d["id"] for d in registry for i in d["identifiers"]
                          if i[0] == "mqtt"}

    @classmethod
    def on_message(cls, _client, _userdata, message):
        device = message.topic.split("/")[1]
        if message.topic.endswith("/latch"):
            if not message.retain:
                cls.latch[device].append(message.payload == b"1")
        else:
            cls.events.append((device, json.loads(message.payload)))

    @staticmethod
    def until(check, timeout=20):
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                if check():
                    return
            except (KeyError, StopIteration, RuntimeError):
                pass
            time.sleep(0.2)
        raise AssertionError("timed out")

    @classmethod
    def state(cls, entity):
        return ha.request("GET", f"/api/states/{entity}", token=cls.token)["state"]

    def overview(self):
        return ha.request("GET", "/api/states/sensor.smart_lock_codes", token=self.token)["attributes"]

    def target(self, code_id, device):
        code = next(c for c in self.overview()["codes"] if c["id"] == code_id)
        return next(d["state"] for d in code["devices"] if d["device"] == device)

    def script(self, script, /, **data):
        return ha.call(self.token, f"script.smartlock_{script}", data)

    def save(self, *devices, **data):
        return self.script("save_code", devices=[self.device_ids[d] for d in devices], **data)

    def sim(self, device, what, value):
        self.client.publish(f"sim/{device}/{what}", value, 1).wait_for_publish(5)

    def opens(self, device, keys):
        before = self.latch[device].count(True)
        self.sim(device, "keys", keys)
        time.sleep(0.8)
        opened = self.latch[device].count(True) > before
        self.sim(device, "skip", "31000")  # close the latch again
        time.sleep(0.2)
        return opened

    def archive(self):
        # Read inside the container: the file is readable only by its owner, root.
        query = ("import json, sqlite3; print(json.dumps(sqlite3.connect('/config/smartlock/smartlock.db').execute("
                 "'SELECT device, log_id, seq, event FROM log ORDER BY device, log_id, seq').fetchall()))")
        output = subprocess.run(["docker", "exec", "smartlock-ha", "python3", "-c", query],
                                check=True, capture_output=True).stdout
        return json.loads(output)

    def test_1_guest_code_on_both_devices(self):
        saved = self.save(FRONT, ROOM, name="Žofie", pin="11223", valid_until="2030-07-01 12:00:00")
        self.assertTrue(saved["ok"], saved)
        self.until(lambda: self.target(saved["id"], FRONT) == self.target(saved["id"], ROOM) == "stored")
        # Summer time: 12:00 in Prague is 10:00 UTC
        self.assertEqual(next(c["valid_until"] for c in self.overview()["codes"]), 1909130400)
        self.assertTrue(self.opens(FRONT, "11223#"))
        self.assertTrue(self.opens(ROOM, "11223"))
        self.assertFalse(self.opens(FRONT, "11224#"))
        self.assertEqual(self.script("show_code", id=saved["id"])["pin"], "11223")
        self.assertNotIn("11223", json.dumps(self.overview()))

    def test_2_leading_zero_and_expiry(self):
        saved = self.save(FRONT, name="Zero", type="resident", pin="012345")
        self.until(lambda: self.target(saved["id"], FRONT) == "stored")
        self.assertTrue(self.opens(FRONT, "012345#"))
        old = self.save(FRONT, name="Old", type="resident", pin="654321", valid_until="2020-01-01 00:00:00")
        self.until(lambda: self.target(old["id"], FRONT) == "stored")
        self.assertFalse(self.opens(FRONT, "654321#"))

    def test_3_offline_device_catches_up(self):
        keep = self.save(FRONT, ROOM, name="Keep", pin="22113")
        gone = self.save(FRONT, ROOM, name="Gone", pin="22114")
        self.until(lambda: self.target(gone["id"], ROOM) == "stored")
        self.sim(ROOM, "power", "off")
        self.until(lambda: not self.overview()["devices"][ROOM]["online"])
        self.script("delete_code", id=gone["id"])
        self.save(FRONT, ROOM, id=keep["id"], name="Keep", pin="22331")
        self.until(lambda: self.target(keep["id"], FRONT) == "stored")
        self.assertEqual(self.target(keep["id"], ROOM), "pending")
        self.sim(ROOM, "power", "on")
        self.until(lambda: self.target(keep["id"], ROOM) == "stored")
        self.until(lambda: gone["id"] not in [c["id"] for c in self.overview()["codes"]])
        self.assertFalse(self.opens(ROOM, "22114"))
        self.assertFalse(self.opens(ROOM, "22113"))
        self.assertTrue(self.opens(ROOM, "22331"))

    def test_4_refused_code_shows_the_reason(self):
        saved = self.save(ROOM, name="Resident", type="resident", pin="777777")
        self.until(lambda: self.target(saved["id"], ROOM) == "rejected")
        self.assertFalse(self.save(FRONT, name="Twice", type="resident", pin="777777")["ok"])

    def test_5_unlatch_and_settings_from_home_assistant(self):
        before = self.latch[FRONT].count(True)
        ha.call(self.token, "lock.unlock", {"entity_id": "lock.front_door"})
        self.until(lambda: self.latch[FRONT].count(True) == before + 1)
        ha.call(self.token, "number.set_value", {"entity_id": "number.front_door_unlatch_time", "value": 3})
        self.until(lambda: self.state("number.front_door_unlatch_time") == "3")
        ha.call(self.token, "text.set_value", {"entity_id": "text.front_door_backlight_on_at", "value": "21:30"})
        self.until(lambda: self.state("text.front_door_backlight_on_at") == "21:30")
        ha.call(self.token, "switch.turn_off", {"entity_id": "switch.front_door_remote_unlatch"})
        self.until(lambda: self.state("switch.front_door_remote_unlatch") == "off")
        self.assertEqual(self.state("number.room_1_unlatch_time"), "5")  # settings are per device

    def test_6_lockout_alert(self):
        for _ in range(5):
            self.sim(FRONT, "keys", "999999#")
        self.until(lambda: self.state("binary_sensor.front_door_keypad_locked_out") == "on")
        notes = ha.websocket(self.token, {"type": "persistent_notification/get"})[0]
        self.assertTrue(any("Door alert" in n["title"] for n in notes))
        self.sim(FRONT, "skip", "300000")
        self.until(lambda: self.state("binary_sensor.front_door_keypad_locked_out") == "off")

    def test_6_dashboard(self):
        dashboard = yaml.safe_load((Path(__file__).parents[2] / "homeassistant/dashboards/smartlock.yaml").read_text())
        cards = [c for c in dashboard["views"][0]["cards"] if c["type"] == "markdown"]
        codes, log = (ha.websocket_template(self.token, c["content"]) for c in cards)

        self.assertIn("| Žofie | guest |  – 01.07.2030 12:00 | Front door: stored<br>Room 1: stored |", codes)
        self.assertIn("rejected (key_not_available)", codes)
        self.assertIn("| front-door | accepted | Žofie |", log)
        for table in (codes, log):  # a blank line would end the table
            rows = [n for n, line in enumerate(table.splitlines()) if line.startswith("|")]
            self.assertEqual(rows, list(range(rows[0], rows[0] + len(rows))))

    def test_7_log_survives_home_assistant_downtime(self):
        subprocess.run(["docker", "kill", "smartlock-ha"], check=True, capture_output=True)
        for _ in range(8):
            self.assertTrue(self.opens(FRONT, "012345#"))
        time.sleep(1)
        subprocess.run([Path(__file__).parents[2] / "dev/test-env.sh", "homeassistant"], check=True, capture_output=True)
        ha.wait_ready()
        newest = max(e["seq"] for d, e in self.events if d == FRONT)
        self.until(lambda: max(r[2] for r in self.archive() if r[0] == FRONT) >= newest, 40)
        seqs = [r[2] for r in self.archive() if r[0] == FRONT]
        self.assertEqual(seqs, list(range(1, newest + 1)))  # complete, every record once


if __name__ == "__main__":
    unittest.main(verbosity=2, failfast=True)
