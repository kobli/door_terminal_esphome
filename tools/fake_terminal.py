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

    fake_terminal.py --http 18880 front-door:"Front door"

serves the web page on http://127.0.0.1:18880 for one device. It starts like a new terminal: set it up on the page, then
log in as admin. Only what the page configures is used for MQTT. Type "help" for the controls.
"""

import argparse
import base64
import hmac
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import itertools
import json
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import threading
import time

import paho.mqtt.client as mqtt

SIM = Path(__file__).parents[1] / "build/core/door_sim"
WEB = Path(__file__).parents[1] / "components/door_terminal/web"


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


class WebDevice:
    """One terminal with its web page. The page and the rules behind it are the real ones; login and HTTPS are not."""

    def __init__(self, args, spec):
        self.name, *_ = spec.split(":")
        self.folder = Path(args.state) / f"web-{self.name}"
        self.numbers, self.answers = itertools.count(), {}
        self.lock, self.ready = threading.Lock(), threading.Event()
        self.process = self.client = None
        self.start()
        handler = type("Handler", (PageHandler,), {"device": self})
        self.server = ThreadingHTTPServer(("127.0.0.1", args.http), handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def start(self):
        self.ready.clear()
        self.process = subprocess.Popen([SIM, self.folder, "door-terminal-abc123", "Door terminal", "0123456789", "1", "web"],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        threading.Thread(target=self.read, args=(self.process,), daemon=True).start()
        self.ready.wait(5)

    def stop(self):
        if self.client is not None:  # first, because it tells the process that the connection is gone
            if self.client.is_connected():
                self.client.publish(self.topic + "/status", "offline", 1, True).wait_for_publish(2)
                self.client.disconnect()
            self.client.loop_stop()
            self.client = None
        self.process.kill()
        self.process.wait()

    def restart(self, erase=False):
        self.stop()
        if erase:
            shutil.rmtree(self.folder)
        self.start()

    def send(self, line):
        with self.lock:
            self.process.stdin.write(line.replace("\n", " ") + "\n")
            self.process.stdin.flush()

    def read(self, process):
        for line in process.stdout:
            kind, *rest = line.rstrip("\n").split("\t")
            if kind == "M":
                host, port, self.hotspot, self.password, self.topic = rest[0], int(rest[1]), rest[2] == "1", rest[3], rest[4]
                if host != "-" and not self.hotspot:
                    self.connect(host, port)
                self.ready.set()
            elif kind == "R":
                self.answers[rest[0]].put((int(rest[1]), rest[2], rest[3]))
            elif kind == "P" and self.client is not None:
                self.client.publish(rest[0], rest[2], 1, rest[1] == "1")
            elif kind == "L":
                print("latch", "on" if rest[0] == "1" else "off", flush=True)

    def connect(self, host, port):
        client = self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"sim-{self.topic}")
        client.will_set(self.topic + "/status", "offline", 1, True)

        def connected(*_):
            client.subscribe([(self.topic + "/set", 1), (self.topic + "/get", 1)])
            client.publish(self.topic + "/status", "online", 1, True)
            self.send("C")

        client.on_connect = connected
        client.on_disconnect = lambda *_: self.send("D")
        client.on_message = lambda _c, _u, m: self.send(
            ("S" if m.topic.endswith("/set") else "G") + m.payload.decode(errors="replace"))
        client.connect_async(host, port)
        client.loop_start()

    def request(self, method, target, body):
        number = str(next(self.numbers))
        self.answers[number] = queue.Queue()
        self.send("\t".join((f"W{number}", method, target, body.replace("\t", " "))))
        try:
            return self.answers[number].get(timeout=5)
        finally:
            del self.answers[number]

    def console(self):
        for line in sys.stdin:
            command, _, value = line.strip().partition(" ")
            if command == "keys":
                self.send("K" + value)
            elif command == "clock":
                self.send("U" + value)
            elif command == "hotspot":
                self.send("H")
                time.sleep(0.2)
                self.restart()
            elif command == "restart":
                self.restart()
            else:
                print("keys 123456# | clock <UTC epoch, 0 = unknown> | hotspot | restart", flush=True)


class PageHandler(BaseHTTPRequestHandler):
    device: WebDevice

    def answer(self, status, body, kind="application/json", **headers):
        data = body.encode() if isinstance(body, str) else body
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        for key, value in headers.items():
            self.send_header(key.replace("_", "-"), value)
        self.end_headers()
        self.wfile.write(data)

    def handle_request(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        if not self.path.startswith("/api/"):
            page = (WEB / "index.html").read_text()
            start, end = page.index("/*TIMEZONES*/"), page.index("/*END*/")
            page = page[:start] + (WEB / "timezones.json").read_text().strip() + page[end:]
            return self.answer(200, page, "text/html; charset=utf-8")
        wanted = "Basic " + base64.b64encode(f"admin:{self.device.password}".encode()).decode()
        if self.device.password and not hmac.compare_digest(self.headers.get("Authorization") or "", wanted):
            return self.answer(401, "{}", WWW_Authenticate='Basic realm="Door terminal"')
        if self.path == "/api/firmware":
            good = body[:1] == b"\xe9" and not self.device.hotspot
            return self.answer(200 if good else 400, json.dumps({"ok": good} | ({} if good else {"error": "bad_firmware"})))
        status, then, text = self.device.request(self.command, self.path, body.decode(errors="replace"))
        self.answer(status, text)
        if then != "0":
            self.device.restart(erase=then == "2")

    do_GET = do_POST = do_PUT = handle_request

    def log_message(self, *_):
        pass


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1883)
    parser.add_argument("--state", default=str(Path(__file__).parents[1] / "dev/data/sim"))
    parser.add_argument("--http", type=int, help="serve the web page of one device on this port")
    parser.add_argument("devices", nargs="+")
    args = parser.parse_args()
    if args.http:
        device = WebDevice(args, args.devices[0])
        print(f"running: http://127.0.0.1:{args.http}", flush=True)
        device.console()
        threading.Event().wait()
    devices = [Device(args, spec) for spec in args.devices]
    print("running:", ", ".join(d.id for d in devices), flush=True)
    threading.Event().wait()


if __name__ == "__main__":
    main()
