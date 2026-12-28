#!/usr/bin/env python3
"""Simulated smart lock devices on a real MQTT broker. They run the real terminal core (door_sim).

    fake_terminal.py --port 18830 front-door:"Front door" room-1:"Room 1":1234

A device is id:name[:keys]; keys without 0 or 5-9 simulate a door handle (no Enter key).
Control a device by publishing to:
    sim/<id>/keys    keys to press, e.g. 12341#
    sim/<id>/skip    milliseconds to skip ahead
    sim/<id>/clock   UTC epoch to set, 0 = clock unknown
    sim/<id>/power   off | on | reset (off keeps the stored data, like a power cut)
Outputs appear on sim/<id>/latch and sim/<id>/light.
"""

import argparse
from pathlib import Path
import subprocess
import threading

import paho.mqtt.client as mqtt

SIM = Path(__file__).parents[1] / "build/core/door_sim"


class Device:
    def __init__(self, args, spec):
        self.id, self.name, *keys = spec.split(":")
        self.keys = keys[0] if keys else "0123456789"
        self.args, self.process = args, None
        self.lock = threading.Lock()
        self.topic = f"smartlock/{self.id}"
        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"sim-{self.id}")
        self.client.will_set(self.topic + "/status", "offline", 1, True)
        self.client.on_connect = self.on_connect
        self.client.on_message = self.on_message
        self.client.on_disconnect = lambda *_: self.send("D")
        self.control = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"sim-control-{self.id}")
        self.control.on_connect = lambda c, *_: c.subscribe(f"sim/{self.id}/+", 1)
        self.control.on_message = self.on_control
        self.control.connect(args.host, args.port)
        self.control.loop_start()
        self.power(True)

    def power(self, on):
        if on and self.process is None:
            enter = "1" if set(self.keys) - set("1234") else "0"
            self.process = subprocess.Popen(
                [SIM, Path(self.args.state) / self.id, self.id, self.name, self.keys, enter],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
            threading.Thread(target=self.read, args=(self.process,), daemon=True).start()
            self.client.connect(self.args.host, self.args.port, keepalive=5)
            self.client.loop_start()
        elif not on and self.process is not None:
            process, self.process = self.process, None
            process.kill()
            process.wait()
            self.client.publish(self.topic + "/status", "offline", 1, True).wait_for_publish(2)
            self.client.disconnect()
            self.client.loop_stop()

    def send(self, line):
        with self.lock:
            if self.process is not None:
                self.process.stdin.write(line.replace("\n", " ") + "\n")
                self.process.stdin.flush()

    def on_connect(self, client, *_):
        client.subscribe([(self.topic + "/set", 1), (self.topic + "/get", 1)])
        client.publish(self.topic + "/status", "online", 1, True)
        self.send("C")

    def on_message(self, _client, _userdata, message):
        self.send(("S" if message.topic.endswith("/set") else "G") + message.payload.decode(errors="replace"))

    def on_control(self, _client, _userdata, message):
        what, value = message.topic.rsplit("/", 1)[1], message.payload.decode()
        if what == "keys":
            self.send("K" + value)
        elif what == "skip":
            self.send("A" + value)
        elif what == "clock":
            self.send("U" + value)
        elif what == "power":
            if value in ("off", "reset"):
                self.power(False)
            if value in ("on", "reset"):
                self.power(True)

    def read(self, process):
        for line in process.stdout:
            kind, *rest = line.rstrip("\n").split("\t", 3)
            if kind == "P":
                self.client.publish(rest[0], rest[2], 1, rest[1] == "1")
            else:
                self.control.publish(f"sim/{self.id}/{'latch' if kind == 'L' else 'light'}", rest[0], 1, True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1883)
    parser.add_argument("--state", default=str(Path(__file__).parents[1] / "dev/data/sim"))
    parser.add_argument("devices", nargs="+")
    args = parser.parse_args()
    devices = [Device(args, spec) for spec in args.devices]
    print("running:", ", ".join(d.id for d in devices), flush=True)
    threading.Event().wait()


if __name__ == "__main__":
    main()
