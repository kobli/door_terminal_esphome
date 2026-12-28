"""Small client for the throwaway test Home Assistant: first-time setup, REST and WebSocket."""

import asyncio
import json
import secrets
import time
import urllib.error
import urllib.parse
import urllib.request

import websockets

URL = "http://127.0.0.1:18123"


def request(method, path, data=None, token=None, form=False):
    body = None
    headers = {}
    if data is not None:
        body = (urllib.parse.urlencode(data) if form else json.dumps(data)).encode()
        headers["Content-Type"] = "application/x-www-form-urlencoded" if form else "application/json"
    if token:
        headers["Authorization"] = f"Bearer {token}"
    req = urllib.request.Request(URL + path, body, headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=30) as response:
            text = response.read().decode()
    except urllib.error.HTTPError as err:
        with err:
            raise RuntimeError(f"{method} {path}: {err.code} {err.read().decode()[:500]}") from err
    return json.loads(text) if text else None


def wait_ready(timeout=90):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            return request("GET", "/api/onboarding")
        except (OSError, RuntimeError):
            time.sleep(1)
    raise TimeoutError("Home Assistant did not start")


def onboard():
    """Creates a throwaway user with a random password and returns an access token."""
    client = URL + "/"
    code = request("POST", "/api/onboarding/users", {
        "client_id": client, "name": "Test", "username": "test", "password": secrets.token_urlsafe(24), "language": "en",
    })["auth_code"]
    token = request("POST", "/auth/token", {"grant_type": "authorization_code", "code": code, "client_id": client},
                    form=True)["access_token"]
    request("POST", "/api/onboarding/core_config", {}, token)
    request("POST", "/api/onboarding/analytics", {}, token)
    websocket(token, {"type": "config/core/update", "time_zone": "Europe/Prague"})
    return token


def add_mqtt(token, broker):
    flow = request("POST", "/api/config/config_entries/flow", {"handler": "mqtt"}, token)
    if flow["type"] == "menu":
        flow = request("POST", f"/api/config/config_entries/flow/{flow['flow_id']}", {"next_step_id": "broker"}, token)
    data = {"broker": broker, "port": 1883, "protocol": "5"}
    for field in flow["data_schema"]:
        if field.get("type") == "expandable":
            data[field["name"]] = {"set_client_cert": False, "set_ca_cert": "off", "transport": "tcp"}
    flow = request("POST", f"/api/config/config_entries/flow/{flow['flow_id']}", data, token)
    if flow["type"] != "create_entry":
        raise RuntimeError(flow)


def websocket(token, *commands):
    """Runs WebSocket commands and returns their results."""
    async def run():
        async with websockets.connect("ws" + URL[4:] + "/api/websocket", max_size=None) as ws:
            await ws.recv()
            await ws.send(json.dumps({"type": "auth", "access_token": token}))
            if json.loads(await ws.recv())["type"] != "auth_ok":
                raise RuntimeError("login refused")
            results = []
            for number, command in enumerate(commands, 1):
                await ws.send(json.dumps(command | {"id": number}))
                reply = json.loads(await asyncio.wait_for(ws.recv(), 60))
                if not reply["success"]:
                    raise RuntimeError(reply["error"])
                results.append(reply["result"])
            return results
    return asyncio.run(run())


def websocket_template(token, template):
    """Renders a template the way a dashboard card does."""
    async def run():
        async with websockets.connect("ws" + URL[4:] + "/api/websocket", max_size=None) as ws:
            await ws.recv()
            await ws.send(json.dumps({"type": "auth", "access_token": token}))
            await ws.recv()
            await ws.send(json.dumps({"id": 1, "type": "render_template", "template": template, "report_errors": True}))
            while True:
                reply = json.loads(await asyncio.wait_for(ws.recv(), 20))
                if reply["type"] == "result" and not reply["success"]:
                    raise RuntimeError(reply["error"])
                if reply["type"] == "event":
                    if "error" in reply["event"]:
                        raise RuntimeError(reply["event"]["error"])
                    return str(reply["event"]["result"])
    return asyncio.run(run())


def call(token, action, data=None):
    domain, service = action.split(".")
    reply = {"return_response": True} if domain == "script" else {}
    return websocket(token, {"type": "call_service", "domain": domain, "service": service,
                             "service_data": data or {}, **reply})[0].get("response")
