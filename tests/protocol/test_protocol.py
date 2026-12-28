"""Protocol tests against a running device. Uses code IDs 900001-900003 and removes them again.

Simulator:   test_protocol.py --port 18830 --device front-door --sim
Real board:  test_protocol.py --host <broker> --device front-door
Without --sim the tests that press keys are skipped. MQTT_USERNAME and MQTT_PASSWORD are read from the environment.
"""

import argparse
import json
import os
import queue
import sys
import time
import unittest

import paho.mqtt.client as mqtt

ARGS = None
IDS = (900001, 900002, 900003)


class ProtocolTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.topic = f"smartlock/{ARGS.device}"
        cls.inbox = queue.Queue()
        cls.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        if os.environ.get("MQTT_USERNAME"):
            cls.client.username_pw_set(os.environ["MQTT_USERNAME"], os.environ.get("MQTT_PASSWORD"))
        if ARGS.ca:
            cls.client.tls_set(ARGS.ca)
        cls.client.on_message = lambda _c, _u, m: cls.inbox.put((m.topic, m.payload.decode(), m.retain))
        cls.client.on_connect = lambda c, *_: c.subscribe([(cls.topic + "/#", 1), (f"sim/{ARGS.device}/latch", 1)])
        cls.client.connect(ARGS.host, ARGS.port)
        cls.client.loop_start()
        cls.retained = {}
        deadline = time.time() + 2
        while time.time() < deadline:
            try:
                topic, payload, _ = cls.inbox.get(timeout=0.2)
                cls.retained[topic.removeprefix(cls.topic)] = payload
            except queue.Empty:
                pass
        if cls.retained.get("/status") != "online":
            raise RuntimeError(f"{ARGS.device} is not online")

    @classmethod
    def tearDownClass(cls):
        cls.client.disconnect()
        cls.client.loop_stop()

    def setUp(self):
        for code_id in IDS:
            self.delete(code_id)

    tearDown = setUp

    def wait(self, suffix, match=lambda _: True, timeout=5):
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                topic, payload, _ = self.inbox.get(timeout=max(0.01, deadline - time.time()))
            except queue.Empty:
                break
            if topic == self.topic + suffix and payload:
                data = json.loads(payload)
                if match(data):
                    return data
        self.fail(f"no matching message on {suffix or 'the device topic'}")

    def set(self, command, raw=None):
        request = f"test-{time.monotonic_ns()}"
        self.client.publish(self.topic + "/set", raw if raw is not None else json.dumps(command | {"request_id": request}), 1)
        result = self.wait("/result", lambda r: raw is not None and "request_id" not in r or r.get("request_id") == request)
        return "ok" if result["ok"] else result["error"]

    def put(self, code_id, pin, **extra):
        return self.set({"pin_code": {"user": code_id, "pin_code": pin, "user_enabled": True, **extra}})

    def delete(self, code_id):
        self.assertEqual(self.set({"pin_code": {"user": code_id, "user_enabled": False, "pin_code": None}}), "ok")

    def read(self, code_id):
        self.client.publish(self.topic + "/get", json.dumps({"pin_code": {"user": code_id}}), 1)
        return self.wait("", lambda m: str(code_id) in m.get("users", {}))["users"][str(code_id)]

    def press(self, keys):
        self.client.publish(f"sim/{ARGS.device}/keys", keys, 1)

    def test_retained_topics(self):
        for suffix in ("/info", "/codes", "/settings", "/state", ""):
            json.loads(self.retained[suffix])
        self.assertEqual(json.loads(self.retained["/info"])["protocol"], 1)
        self.assertNotIn("users", json.loads(self.retained[""]))
        self.assertNotIn("action", json.loads(self.retained[""]))

    def test_code_lifecycle(self):
        self.assertEqual(self.read(IDS[0]), {"status": "available"})
        self.assertEqual(self.put(IDS[0], "11223", name="Žluťoučký", mode="create", valid_until=1900000000), "ok")
        self.assertEqual(self.read(IDS[0]), {"status": "enabled", "pin_code": "11223"})
        self.assertEqual(self.put(IDS[0], "11224", mode="create"), "id_in_use")
        self.assertEqual(self.put(IDS[1], "11223"), "duplicate_pin")
        self.assertEqual(self.read(IDS[0])["pin_code"], "11223")
        self.client.publish(self.topic + "/get", '{"codes":true}', 1)
        codes = {c["id"]: c for c in self.wait("/codes")["codes"]}
        self.assertEqual(codes[IDS[0]], {"id": IDS[0], "name": "Žluťoučký", "type": "guest", "enabled": True,
                                         "valid_until": 1900000000})
        self.delete(IDS[0])
        self.assertEqual(self.read(IDS[0])["status"], "available")

    def test_malformed_input(self):
        for raw in ("x", "[]", "{", '"text"', "1", "{}", "\x00\x01", '{"pin_code":' * 50):
            self.assertNotEqual(self.set(None, raw), "ok", raw)
        self.assertEqual(self.put(IDS[0], 11223), "bad_pin")
        self.assertEqual(self.put(IDS[0], "abc12"), "key_not_available")
        self.assertEqual(self.set({"settings": {"unlatch_seconds": 0}}), "bad_value")
        self.assertEqual(self.read(IDS[0])["status"], "available")

    def test_settings(self):
        old = json.loads(self.retained["/settings"])["unlatch_seconds"]
        new = 4 if old != 4 else 3
        self.assertEqual(self.set({"settings": {"unlatch_seconds": new}}), "ok")
        self.assertEqual(self.set({"settings": {"unlatch_seconds": old}}), "ok")
        self.assertEqual(self.set({"settings": {"nonsense": 1}}), "unknown_setting")

    def test_keypad(self):
        if not ARGS.sim:
            self.skipTest("needs --sim")
        enter = "#" if json.loads(self.retained["/info"])["capabilities"]["enter_key"] else ""
        self.assertEqual(self.put(IDS[0], "11223", name="Anna"), "ok")
        self.press("11223" + enter)
        action = self.wait("", lambda m: "action" in m)
        self.assertEqual((action["state"], action["action"], action["action_user"]), ("UNLOCK", "keypad_unlock", IDS[0]))
        self.press("11224" + enter)
        event = self.wait("/event", lambda e: e["event_type"] == "invalid")
        self.assertEqual(event["length"], 5)
        self.assertNotIn("11224", json.dumps(event))
        self.assertEqual(self.put(IDS[1], "11244", valid_until=1000), "ok")
        self.press("11244" + enter)
        self.assertEqual(self.wait("/event", lambda e: e.get("id") == IDS[1] and e["source"] == "keypad")["event_type"],
                         "expired")
        self.press("11223" + enter)  # resets the failure count
        self.wait("/event", lambda e: e["event_type"] == "accepted")

    def test_retained_unlatch_is_ignored(self):
        if not ARGS.sim:
            self.skipTest("needs --sim")
        self.client.publish(f"sim/{ARGS.device}/power", "off", 1)
        time.sleep(0.5)
        self.client.publish(self.topic + "/set", '{"state":"UNLOCK","request_id":"stale"}', 1, retain=True)
        self.client.publish(f"sim/{ARGS.device}/power", "on", 1)
        # Either the device refuses it or its own clean-up on connecting removed it first.
        time.sleep(1.5)
        seen = []
        while not self.inbox.empty():
            seen.append(self.inbox.get())
        self.assertFalse([m for m in seen if m[0].endswith("/latch") and m[1] == "1"])
        for topic, payload, _ in seen:
            if topic.endswith("/result") and "stale" in payload:
                self.assertEqual(json.loads(payload)["error"], "just_connected")
        self.client.subscribe(self.topic + "/set", 1)
        time.sleep(0.5)
        while not self.inbox.empty():
            topic, payload, retain = self.inbox.get()
            self.assertFalse(topic.endswith("/set") and retain and payload, "still retained on the broker")

    def test_log_batches(self):
        info = json.loads(self.retained["/info"])
        self.assertTrue(info["capabilities"]["log"])
        self.client.publish(self.topic + "/get", '{"log":{"from":1}}', 1)
        batch = self.wait("/log", timeout=8)
        seqs = [r["seq"] for r in batch["records"]]
        self.assertEqual(seqs, sorted(set(seqs)))
        self.assertEqual((batch["from"], batch["to"]), (seqs[0], seqs[-1]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1883)
    parser.add_argument("--device", required=True)
    parser.add_argument("--ca", help="CA certificate, enables TLS")
    parser.add_argument("--sim", action="store_true")
    ARGS, rest = parser.parse_known_args()
    unittest.main(argv=[sys.argv[0], *rest])
