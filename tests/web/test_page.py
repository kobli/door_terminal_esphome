"""The web page in a real browser, on the simulated terminal. Run with dev/web-test.sh."""

import base64
import http.client
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request

from playwright.sync_api import expect, sync_playwright

ROOT = Path(__file__).parents[2]
PASSWORD = "correct horse 1"
HTML = "<img src=x onerror=alert(1)>"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Terminal:
    def __init__(self):
        self.folder = tempfile.TemporaryDirectory()
        self.port = free_port()
        self.url = f"http://127.0.0.1:{self.port}"
        self.process = subprocess.Popen([sys.executable, ROOT / "tools/fake_terminal.py", "--state", self.folder.name, "--http",
                                         str(self.port), "test"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        while not (line := self.process.stdout.readline()).startswith("running"):
            assert line, "the simulator ended"

    def stop(self):
        self.process.terminate()
        self.process.wait()
        self.process.stdin.close()
        self.process.stdout.close()
        self.folder.cleanup()

    def tell(self, line):
        self.process.stdin.write(line + "\n")
        time.sleep(0.5)

    def api(self, path, body=None, password=PASSWORD):
        request = urllib.request.Request(f"{self.url}/api/{path}", None if body is None else json.dumps(body).encode())
        request.add_header("Authorization", "Basic " + base64.b64encode(f"admin:{password}".encode()).decode())
        try:
            with urllib.request.urlopen(request, timeout=10) as response:
                return response.status, json.load(response)
        except urllib.error.HTTPError as error:
            with error:
                return error.code, json.load(error)

    def back(self):
        """The state after a restart. It can take seconds, because the MQTT client first finishes waiting for its broker."""
        for _ in range(100):
            time.sleep(0.2)
            try:
                return self.api("state")[1]
            except (OSError, http.client.HTTPException):
                pass
        raise AssertionError("the simulated terminal did not come back")

    def set_up(self, **changes):
        zone = {"name": "Europe/Prague", "offset": -3600, "summer": -7200, "start": [1, 3, 5, 0, 0, 7200], "end": [1, 10, 5, 0, 0, 10800]}
        status, answer = self.api("config", {"name": "front-door", "password": PASSWORD, "relay": "high", "timezone": zone,
                                             "wifi": {"ssid": "Home", "password": "wifi-password"}} | changes)
        assert answer.get("ok"), answer
        time.sleep(0.5)


class PageTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        playwright = sync_playwright().start()
        cls.addClassCleanup(playwright.stop)
        installed = os.environ.get("CHROMIUM") or next((p for p in ("/usr/bin/chromium",) if Path(p).exists()), None)
        cls.browser = playwright.chromium.launch(executable_path=installed)
        cls.addClassCleanup(cls.browser.close)

    def setUp(self):
        self.terminal = Terminal()
        self.addCleanup(self.terminal.stop)

    def open(self, language="en-US", password=PASSWORD, **options):
        # A browser abroad: the page must still show the time of the terminal.
        login = {"username": "admin", "password": password} if password else None
        context = self.browser.new_context(locale=language, timezone_id="America/New_York", http_credentials=login, **options)
        self.addCleanup(context.close)
        page = context.new_page()
        page.set_default_timeout(5000)
        self.problems = []
        page.on("pageerror", lambda error: self.problems.append(str(error)))
        page.on("dialog", lambda dialog: (self.problems.append("script from a name ran"), dialog.dismiss()))
        page.goto(self.terminal.url)
        return page

    def tearDown(self):
        self.assertEqual(getattr(self, "problems", []), [])

    def picture(self, page, name):
        if folder := os.environ.get("SCREENSHOTS"):
            page.screenshot(path=Path(folder) / f"{name}.png", full_page=True)

    def fits(self, page):
        self.assertTrue(page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "the page is wider than the screen")

    def tab(self, page, name):
        page.locator("nav button", has_text=name).click()

    def test_setup(self):
        page = self.open(password=None, viewport={"width": 390, "height": 800})
        setup = page.locator("#setup")
        expect(setup.locator(".address")).to_contain_text("https://door-terminal-abc123.local")
        expect(page.locator("nav")).to_have_count(0)
        # Pins, for wiring before the setup
        install = page.locator("#install")
        expect(install.locator("tbody tr")).to_have_count(9)
        expect(install).to_contain_text("Latch relay")
        expect(install).to_contain_text("D26")
        self.assertEqual(page.locator("#networks option").nth(1).get_attribute("value"), HTML)
        self.fits(page)
        self.picture(page, "setup-phone")
        # The relay must be chosen; there is no safe default
        setup.locator("[name=display_name]").fill("Příliš žluťoučký kůň!")
        expect(setup.locator(".address")).to_contain_text("https://prilis-zlutoucky-kun.local")
        setup.locator("[name=display_name]").fill(HTML)
        setup.locator("[name=password]").fill(PASSWORD)
        setup.locator("[name=ssid]").fill("Home")
        setup.locator("[name=wifi_password]").fill("wifi-password")
        setup.locator("[name=zone]").select_option("Europe/Prague")
        setup.locator("button.main").click()
        expect(setup.locator("[role=alert]")).to_have_text("Choose the type of the relay.")
        setup.locator("[name=relay][value=low]").check()
        setup.locator("button.main").click()
        expect(page.locator("#leaving a")).to_have_attribute("href", "https://img-src-x-onerror-alert-1.local/")
        self.picture(page, "setup-done")
        time.sleep(0.5)
        self.assertEqual(self.terminal.api("state", password="wrong")[0], 401)
        state = self.terminal.api("state")[1]
        self.assertEqual((state["config"]["name"], state["config"]["relay"], state["config"]["timezone"]), ("img-src-x-onerror-alert-1", "low", "Europe/Prague"))
        self.assertFalse(state["setup_only"])
        self.assertEqual(state["config"]["display_name"], HTML)
        page = self.open()
        expect(page.locator("h1")).to_have_text(HTML)

    def test_codes(self):
        self.terminal.set_up()
        page = self.open()
        expect(page.locator("#codes")).to_contain_text("No codes yet.")
        # A guest gets a random code with dates
        page.locator("button.create").click()
        form = page.locator("dialog form")
        self.assertRegex(form.locator("[name=pin]").input_value(), "^[0-9]{5}$")
        self.assertRegex(form.locator("[name=from]").input_value(), "T12:00$")
        # Digits are checked while typing
        form.locator("[name=pin]").fill("123")
        expect(form.locator("button.main")).to_be_disabled()
        expect(form.locator("[role=status]", has_text="Needs at least 4 digits.")).to_be_visible()
        form.locator("[name=pin]").fill("1230")
        expect(form.locator("button.main")).to_be_enabled()
        form.locator("[name=pin]").fill("12341")
        form.locator("[name=name]").fill(HTML)
        form.locator("[name=from]").fill("2026-07-01T12:00")
        # As in Home Assistant: a number of days and a time instead of a date
        self.assertEqual((form.locator("[name=days]").input_value(), form.locator("[name=time]").input_value()), ("1", "10:00"))
        expect(form.locator(".until")).to_have_text("Valid until Thu, July 2, 2026 at 10:00 AM")
        form.locator("[name=days]").fill("")
        expect(form.locator("[name=time]")).to_be_disabled()
        expect(form.locator(".until")).to_have_text("")
        form.locator("[name=days]").fill("5114")
        form.locator("[name=uses]").fill("3")
        self.picture(page, "code-form")
        form.locator("button.main").click()
        expect(page.locator("dialog")).to_have_count(0)
        row = page.locator("table.codes tbody tr")
        expect(row).to_contain_text(HTML)
        expect(row).to_contain_text("3 / 3")
        expect(row).to_contain_text("Active")
        code = self.terminal.api("state")[1]["codes"][0]
        # 12:00 and 10:00 in Prague are two hours less in UTC in summer
        self.assertEqual((code["valid_from"], code["valid_until"]), (1782900000, 2224742400))
        # The simulated keypad uses it once
        self.terminal.tell("keys 12341#")
        page.reload()
        expect(row).to_contain_text("2 / 3")
        expect(page.locator("#latch")).to_have_text("Unlatched")
        # Changing the name keeps everything else
        row.locator("button.edit").click()
        expect(page.locator("dialog [name=days]")).to_have_value("5114")
        page.locator("dialog [name=name]").fill("Žofie")
        page.locator("dialog button.main").click()
        expect(row).to_contain_text("Žofie")
        changed = self.terminal.api("state")[1]["codes"][0]
        self.assertEqual({**changed, "name": "", "local_change": 0}, {**code, "name": "", "uses": 1, "local_change": 0})
        # A resident has no dates; days alone count from today
        page.locator("button.create").click()
        page.locator("dialog [name=type][value=resident]").check()
        expect(page.locator("dialog [name=from]")).to_have_value("")
        expect(page.locator("dialog [name=days]")).to_have_value("")
        page.locator("dialog button", has_text="Cancel").click()
        # The same digits cannot be used twice
        page.locator("button.create").click()
        page.locator("dialog [name=pin]").fill("12341")
        expect(page.locator("dialog [role=status]").first).to_have_text("Already used for Žofie.")
        page.locator("dialog button", has_text="Cancel").click()
        self.picture(page, "codes")
        row.locator("button.delete").click()
        page.locator("dialog button.main").click()
        expect(page.locator("#codes")).to_contain_text("No codes yet.")

    def test_unlatch_log_settings(self):
        self.terminal.set_up()
        page = self.open()
        page.locator("button.unlatch").click()
        page.locator("dialog button.main").click()
        expect(page.locator("#latch")).to_have_text("Unlatched")
        # Enough wrong codes for a second page of the log, with the lockout off
        self.terminal.api("command", {"settings": {"lockout_enabled": False, "guest_limit_failures": 5}})
        for _ in range(6):
            self.terminal.tell("keys " + "11111#" * 10)
        self.tab(page, "Log")
        page.reload()
        expect(page.locator("#problems")).to_contain_text("Guest codes paused")
        page.locator("#problems button").click()
        expect(page.locator("#problems")).to_have_count(0)
        self.tab(page, "Log")
        rows = page.locator("#log tbody tr")
        expect(rows).to_have_count(50)
        expect(rows.first).to_contain_text("Guest codes resumed")
        page.locator("button.older").click()
        expect(rows.last).to_contain_text("Started")
        expect(page.locator("#log")).to_contain_text("Unlatched remotely")
        expect(page.locator("button.older")).to_have_count(0)
        self.picture(page, "log")
        self.tab(page, "Settings")
        settings = page.locator("#settings")
        expect(settings.locator("input")).to_have_count(17)
        settings.locator("[name=unlatch_seconds]").fill("9")
        settings.locator("[name=remote_unlatch]").uncheck()
        settings.locator("[name=backlight_on]").fill("21:30")
        settings.locator("button.main").click()
        expect(settings.locator("[role=status]")).to_have_text("Saved.")
        self.picture(page, "settings")
        saved = self.terminal.api("state")[1]["settings"]
        self.assertEqual((saved["unlatch_seconds"], saved["remote_unlatch"], saved["backlight_on"]), (9, False, "21:30"))
        page.locator("button.unlatch").click()
        page.locator("dialog button.main").click()
        expect(page.locator("dialog [role=alert]")).to_contain_text("turned off")

    def test_system(self):
        self.terminal.set_up()
        self.terminal.api("command", {"pin_code": {"pin_code": "123456", "name": "Anna"}})
        page = self.open()
        self.tab(page, "System")
        self.picture(page, "system")
        # Turning MQTT on keeps the codes and says where they go
        network = page.locator("#network")
        network.locator("[name=mqtt]").check()
        expect(network).to_contain_text("with their digits, are sent there")
        # Suggested from the name, but free: MQTT allows underscores, the address does not
        expect(network.locator("[name=mqtt_name]")).to_have_value("front-door")
        network.locator("[name=mqtt_name]").fill("front_door")
        expect(network).to_contain_text("smartlock/front_door")
        network.locator("[name=display_name]").fill("Main entrance")
        expect(network.locator(".address")).to_contain_text("https://main-entrance.local")
        expect(network.locator("[name=mqtt_name]")).to_have_value("front_door")
        network.locator("[name=host]").fill("127.0.0.1")
        network.locator("[name=port]").fill("1")
        network.locator("button.main").click()
        expect(network.locator("[role=alert]")).to_contain_text("CA certificate")
        network.locator("[name=tls]").uncheck()
        expect(network.locator(".plain")).to_be_visible()
        network.locator("button.main").click()
        expect(page.locator("#leaving")).to_be_visible()
        self.assertEqual([c["name"] for c in self.terminal.back()["codes"]], ["Anna"])
        # Without a connection, codes can be managed here and wait for Home Assistant
        page.reload()
        expect(page.locator("header")).to_contain_text("MQTT not connected")
        page.locator("button.create").click()
        expect(page.locator("dialog .this-door")).to_contain_text("only to this door")
        page.locator("dialog [name=name]").fill("Outage")
        page.locator("dialog button.main").click()
        row = page.locator("table.codes tbody tr", has_text="Outage")
        expect(row.locator(".not-synced")).to_be_visible()
        self.picture(page, "codes-not-synced")
        row.locator("button.delete").click()
        expect(page.locator("dialog")).to_contain_text("only to this door")
        page.locator("dialog button.main").click()
        expect(row).to_have_count(0)
        expect(page.locator(".open-deletions")).to_contain_text(": 1.")
        expect(page.locator("h1")).to_have_text("Main entrance")
        config = self.terminal.api("state")[1]["config"]
        self.assertEqual((config["name"], config["mqtt"]["name"]), ("main-entrance", "front_door"))
        # Firmware: a wrong file changes nothing
        self.tab(page, "System")
        firmware = page.locator("#firmware")
        firmware.locator("input").set_input_files({"name": "x.bin", "mimeType": "", "buffer": b"nonsense"})
        firmware.locator("button").click()
        expect(firmware.locator("[role=status]")).to_contain_text("not a firmware")
        firmware.locator("input").set_input_files({"name": "x.bin", "mimeType": "", "buffer": b"\xe9" + bytes(200000)})
        firmware.locator("button").click()
        expect(firmware.locator("[role=status]")).to_contain_text("Installed")
        # Factory reset
        page.reload()
        self.tab(page, "System")
        page.locator("#reset button").click()
        page.locator("dialog button.main").click()
        expect(page.locator("#leaving")).to_contain_text("Everything is deleted")
        state = self.terminal.back()
        self.assertEqual((state["configured"], state["code_count"], state["config"]["ssid"]), (False, 0, ""))

    def test_language(self):
        page = self.open(password=None)
        page.locator("[name=ssid]").fill("Typed before")
        page.locator("[name=relay][value=low]").check()
        page.locator("select.language").select_option("cs")
        expect(page.locator("h2").first).to_have_text("Nastavení terminálu")
        expect(page.locator("html")).to_have_attribute("lang", "cs")
        # Nothing typed is lost, and the choice stays
        expect(page.locator("[name=ssid]")).to_have_value("Typed before")
        expect(page.locator("[name=relay][value=low]")).to_be_checked()
        page.reload()
        expect(page.locator("h2").first).to_have_text("Nastavení terminálu")
        page.locator("select.language").select_option("")
        expect(page.locator("h2").first).to_have_text("Set up the terminal")

    def test_hotspot_with_button(self):
        self.terminal.set_up()
        self.terminal.api("command", {"pin_code": {"pin_code": "123456", "name": "Anna"}})
        self.terminal.tell("hotspot")
        self.assertEqual(self.terminal.api("state", password="")[0], 401)
        page = self.open()
        expect(page.locator("#setup")).to_contain_text("Codes and settings stay")
        expect(page.locator("body")).not_to_contain_text("123456")
        # Only the Wi-Fi changes; the passwords left empty and the address stay
        expect(page.locator("[name=display_name]")).to_have_value("Front door")
        expect(page.locator(".address")).to_contain_text("https://front-door.local")
        page.locator("[name=ssid]").fill("New")
        page.locator("[name=wifi_password]").fill("new-password")
        page.locator("#setup button.main").click()
        expect(page.locator("#leaving")).to_contain_text("New")
        time.sleep(0.5)
        state = self.terminal.api("state")[1]
        self.assertEqual((state["setup_only"], state["config"]["ssid"], len(state["codes"])), (False, "New", 1))

    def test_czech_on_a_phone(self):
        self.terminal.set_up()
        self.terminal.api("command", {"pin_code": {"pin_code": "123456", "name": "Somebody with a rather long name 12"}})
        page = self.open("cs-CZ", viewport={"width": 360, "height": 740})
        expect(page.locator("#codes")).to_contain_text("neomezeně")
        self.picture(page, "codes-phone")
        for name in ("Kódy", "Záznamy", "Nastavení", "Systém"):
            self.tab(page, name)
            self.fits(page)
        expect(page.locator("#install")).to_contain_text("Řádek klávesnice 1")
        self.tab(page, "Nastavení")
        expect(page.locator("#settings")).to_contain_text("Doba otevření")


if __name__ == "__main__":
    unittest.main()
