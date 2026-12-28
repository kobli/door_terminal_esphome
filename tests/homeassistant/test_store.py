"""Run with: python3 -m unittest discover tests/homeassistant"""

import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).parents[2] / "homeassistant/smartlock"))
import smartlock  # noqa: E402


class StoreTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.path = Path(self.dir.name) / "test.db"

    def run_(self, command, **data):
        return smartlock.run(self.path, command, data)

    def message(self, device, kind, payload):
        topic = f"smartlock/{device}" + (f"/{kind}" if kind else "")
        return self.run_("message", topic=topic, payload=payload if isinstance(payload, str) else json.dumps(payload))

    def online(self, *devices):
        for device in devices:
            self.message(device, "status", "online")

    def commands(self, result):
        return [(m["topic"].split("/")[1], json.loads(m["payload"])) for m in result["publish"]
                if json.loads(m["payload"]) != {"log": {}}]

    def states(self, result, index=0):
        return {t["device"]: (t["wanted"], t["state"], t["error"]) for t in result["overview"]["codes"][index]["devices"]}

    def test_one_code_on_two_devices_one_offline(self):
        self.online("front")
        result = self.run_("save", name="Anna", devices=["front", "room"])
        self.assertRegex(result["pin"], "^[1-4]{5}$")
        self.assertIn("no end date", result["warning"])
        [(device, command)] = self.commands(result)
        self.assertEqual((device, command["pin_code"]["mode"]), ("front", "create"))
        result = self.message("front", "result", {"request_id": command["request_id"], "ok": True})
        self.assertEqual(self.states(result), {"front": ("put", "stored", None), "room": ("put", "pending", None)})
        [(device, command)] = self.commands(self.message("room", "status", "online"))
        self.assertEqual(device, "room")
        result = self.message("room", "result", {"request_id": command["request_id"], "ok": False, "error": "full"})
        self.assertEqual(self.states(result)["room"], ("put", "rejected", "full"))

    def test_delete_while_offline(self):
        self.online("front")
        saved = self.run_("save", name="Anna", devices=["front"])
        self.message("front", "result", {"request_id": self.commands(saved)[0][1]["request_id"], "ok": True})
        self.message("front", "status", "offline")
        result = self.run_("delete", id=saved["id"])
        self.assertEqual(result["publish"], [])
        self.assertEqual(self.states(result), {"front": ("delete", "pending", None)})
        [(_, command)] = self.commands(self.message("front", "status", "online"))
        self.assertIsNone(command["pin_code"]["pin_code"])
        self.assertFalse(command["pin_code"]["user_enabled"])
        result = self.message("front", "result", {"request_id": command["request_id"], "ok": True})
        self.assertEqual(result["overview"]["codes"], [])
        again = self.run_("save", name="Bob", devices=["front"])
        self.assertGreater(again["id"], saved["id"])  # numbers are never reused

    def test_late_answer_to_an_older_change_is_ignored(self):
        self.online("front")
        first = self.run_("save", name="Anna", devices=["front"])
        self.run_("save", id=first["id"], name="Anna B", devices=["front"])
        result = self.message("front", "result", {"request_id": self.commands(first)[0][1]["request_id"], "ok": True})
        self.assertEqual(self.states(result)["front"][1], "pending")

    def test_removing_a_device_from_a_code_deletes_it_there(self):
        self.online("front", "room")
        saved = self.run_("save", name="Anna", devices=["front", "room"])
        commands = dict(self.commands(self.run_("save", id=saved["id"], name="Anna", devices=["front"])))
        self.assertIsNone(commands["room"]["pin_code"]["pin_code"])
        self.assertEqual(commands["front"]["pin_code"]["pin_code"], saved["pin"])

    def test_erased_device_gets_its_codes_back(self):
        self.online("front")
        saved = self.run_("save", name="Anna", devices=["front"])
        self.message("front", "result", {"request_id": self.commands(saved)[0][1]["request_id"], "ok": True})
        self.assertEqual(self.message("front", "codes", {"codes": [{"id": saved["id"], "name": "Anna"}]})["publish"], [])
        self.assertEqual(len(self.message("front", "codes", {"codes": []})["publish"]), 1)

    def test_import_after_losing_the_store(self):
        codes = [{"id": 7, "name": "Anna", "type": "guest", "enabled": True, "valid_until": 1900000000}]
        self.online("front")
        result = self.message("front", "codes", {"codes": codes})
        self.assertEqual(result["overview"]["devices"]["front"]["unknown_codes"], [7])
        [(_, request)] = self.commands(self.run_("import", device="front"))
        self.assertEqual(request, {"pin_code": {"user": 7}})
        result = self.message("front", "", {"state": "LOCK", "users": {"7": {"status": "enabled", "pin_code": "12341"}}})
        self.assertEqual(result["overview"]["devices"]["front"]["unknown_codes"], [])
        self.assertEqual(self.run_("show", id=7)["pin"], "12341")
        self.assertGreater(self.run_("save", name="Bob", devices=["front"])["id"], 7)

    def test_refused_input(self):
        ok = {"name": "Anna", "devices": ["front"], "pin": "12341"}
        self.assertTrue(self.run_("save", **ok)["ok"])
        for change in ({"name": ""}, {"devices": []}, {"pin": "12345"}, {"pin": "12a41"}, {"pin": "12341"},
                       {"pin": "11111", "valid_from": 20, "valid_until": 10}, {"pin": "", "length": 3},
                       {"pin": "11111", "name": "ž" * 20}, {"pin": "11111", "id": 99}, {"pin": "11111", "type": "x"}):
            result = self.run_("save", **{**ok, **change})
            self.assertFalse(result["ok"], change)
        self.assertEqual(len(self.run_("overview")["overview"]["codes"]), 1)

    def test_log_is_stored_once_and_confirmed(self):
        records = [{"seq": n, "time": 1800000000 + n, "event_type": "accepted", "source": "keypad", "id": 1,
                    "name": "Anna", "type": "guest", "length": 5} for n in range(11, 14)]
        batch = {"log_id": 5, "from": 11, "to": 13, "lost": 10, "records": records}
        for _ in range(2):
            result = self.message("front", "log", batch)
            self.assertEqual(self.commands(result), [("front", {"log_ack": 13, "log_id": 5})])
        self.assertEqual(len(self.run_("log")["records"]), 3)
        self.assertEqual(result["overview"]["lost_records"], 10)
        self.message("front", "log", batch | {"log_id": 6, "lost": 0})  # the device's log started over
        self.assertEqual(len(self.run_("log")["records"]), 6)

    def test_digits_never_in_overview(self):
        self.run_("save", name="Anna", devices=["front"], pin="31415926", type="resident")
        self.assertNotIn("31415926", json.dumps(self.run_("overview")))
        self.assertEqual(self.path.stat().st_mode & 0o77, 0)


if __name__ == "__main__":
    unittest.main()
