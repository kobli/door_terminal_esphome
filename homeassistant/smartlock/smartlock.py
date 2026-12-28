"""Keeps the wanted codes and the permanent access log for all smart lock devices.

Home Assistant calls this through shell_command (see packages/smartlock.yaml):
    python3 smartlock.py <command> <base64 JSON>
It prints one JSON object. "publish" lists MQTT messages Home Assistant must send.

Only the standard library is used, so it runs in every Home Assistant installation.
"""

import base64
import json
import os
from pathlib import Path
import secrets
import sqlite3
import sys
import time

ROOT = "smartlock"
GUEST_KEYS = "1234"

SCHEMA = """
CREATE TABLE IF NOT EXISTS codes (
    id INTEGER PRIMARY KEY AUTOINCREMENT,  -- never reused, old log records refer to it
    name TEXT NOT NULL, type TEXT NOT NULL, pin TEXT NOT NULL,
    valid_from INTEGER NOT NULL, valid_until INTEGER NOT NULL, max_uses INTEGER NOT NULL,
    revision INTEGER NOT NULL DEFAULT 1);
CREATE TABLE IF NOT EXISTS targets (
    code_id INTEGER NOT NULL, device TEXT NOT NULL,
    wanted TEXT NOT NULL,                  -- put | delete
    state TEXT NOT NULL,                   -- pending | stored | rejected
    error TEXT, was_stored INTEGER NOT NULL DEFAULT 0, revision INTEGER NOT NULL,
    PRIMARY KEY (code_id, device));
CREATE TABLE IF NOT EXISTS devices (
    device TEXT PRIMARY KEY, name TEXT, online INTEGER NOT NULL DEFAULT 0, codes TEXT NOT NULL DEFAULT '[]');
CREATE TABLE IF NOT EXISTS log (
    device TEXT NOT NULL, log_id INTEGER NOT NULL, seq INTEGER NOT NULL,
    time INTEGER, received INTEGER NOT NULL, event TEXT NOT NULL, source TEXT,
    code_id INTEGER, name TEXT, type TEXT, length INTEGER,
    PRIMARY KEY (device, log_id, seq));
CREATE TABLE IF NOT EXISTS lost (
    device TEXT NOT NULL, log_id INTEGER NOT NULL, before_seq INTEGER NOT NULL, count INTEGER NOT NULL,
    received INTEGER NOT NULL, PRIMARY KEY (device, log_id, before_seq));
"""


class UserError(Exception):
    """Something the person can fix; the text is shown to them."""


class Store:
    def __init__(self, path):
        path = Path(path)
        if not path.exists():
            path.touch(mode=0o600)  # contains the codes
        self.db = sqlite3.connect(path, timeout=20)
        self.db.row_factory = sqlite3.Row
        self.db.executescript(SCHEMA)
        self.db.execute("BEGIN IMMEDIATE")
        self.publish = []

    def close(self):
        self.db.commit()
        self.db.close()

    # ---- commands

    def save(self, data):
        """Create a code, or change it if an ID is given."""
        code_id = data.get("id")
        kind = data.get("type") or "guest"
        if kind not in ("guest", "resident"):
            raise UserError("The type must be guest or resident.")
        name = str(data.get("name") or "").strip()
        if not name:
            raise UserError("Enter a name.")
        if len(name.encode()) > 39:
            raise UserError("The name is too long (39 characters, fewer with accents).")
        devices = sorted(set(data.get("devices") or []))
        if not devices:
            raise UserError("Select at least one device.")
        old = self._code(code_id) if code_id else None
        # Home Assistant templates turn "01234" into a number, so it sends the digits with a leading x.
        pin = str(data.get("pin") or "").removeprefix("x").strip()
        if not pin:
            pin = old["pin"] if old else self._new_pin(kind, int(data.get("length") or (5 if kind == "guest" else 6)))
        if not (pin.isascii() and pin.isdigit()):
            raise UserError("The code may contain only digits.")
        if kind == "guest" and set(pin) - set(GUEST_KEYS):
            raise UserError("Guest codes may contain only the digits 1-4, the door handles have no others.")
        valid_from, valid_until = int(data.get("valid_from") or 0), int(data.get("valid_until") or 0)
        if valid_until and valid_until <= valid_from:
            raise UserError("The end must be after the start.")
        if self.db.execute("SELECT 1 FROM codes WHERE pin = ? AND id != ?", (pin, code_id or 0)).fetchone():
            raise UserError("Another code already uses these digits.")

        values = (name, kind, pin, valid_from, valid_until, int(data.get("max_uses") or 0))
        if old:
            self.db.execute(
                "UPDATE codes SET name=?, type=?, pin=?, valid_from=?, valid_until=?, max_uses=?,"
                " revision=revision+1 WHERE id=?",
                (*values, code_id),
            )
        else:
            code_id = self.db.execute(
                "INSERT INTO codes (name, type, pin, valid_from, valid_until, max_uses) VALUES (?,?,?,?,?,?)", values
            ).lastrowid
        revision = self._code(code_id)["revision"]
        for row in self.db.execute("SELECT device FROM targets WHERE code_id = ?", (code_id,)).fetchall():
            if row["device"] not in devices:
                self._want(code_id, row["device"], "delete", revision)
        for device in devices:
            self._want(code_id, device, "put", revision)
        warning = None
        if kind == "guest" and not valid_until:
            warning = "This guest code has no end date."
        return {"id": code_id, "pin": pin, "pin_text": " ".join(pin), "warning": warning}

    def delete(self, data):
        code = self._code(data.get("id"))
        revision = code["revision"] + 1
        self.db.execute("UPDATE codes SET revision = ? WHERE id = ?", (revision, code["id"]))
        for row in self.db.execute("SELECT device FROM targets WHERE code_id = ?", (code["id"],)).fetchall():
            self._want(code["id"], row["device"], "delete", revision)
        self._forget_if_gone(code["id"])
        return {"id": code["id"]}

    def show(self, data):
        code = self._code(data.get("id"))
        return {"id": code["id"], "name": code["name"], "pin": code["pin"], "pin_text": " ".join(code["pin"])}

    def import_codes(self, data):
        """Ask a device for codes this store does not know, e.g. after the store was lost."""
        device = data["device"]
        unknown = self._unknown(device)
        for item in unknown:
            self._send(device, "get", {"pin_code": {"user": item["id"]}})
        return {"requested": len(unknown)}

    def forget_device(self, data):
        """Remove a device that no longer exists, so its codes do not stay pending forever."""
        ids = [r["code_id"] for r in self.db.execute("SELECT code_id FROM targets WHERE device=?", (data["device"],))]
        self.db.execute("DELETE FROM targets WHERE device = ?", (data["device"],))
        self.db.execute("DELETE FROM devices WHERE device = ?", (data["device"],))
        for code_id in ids:
            wanted = self.db.execute("SELECT 1 FROM targets WHERE code_id=? AND wanted='put'", (code_id,)).fetchone()
            if not wanted:
                self._forget_if_gone(code_id)
        return {}

    def overview(self, data):
        return {}

    def log(self, data):
        rows = self.db.execute(
            "SELECT device, time, received, event, source, code_id AS id, name, type, length FROM log"
            " WHERE (? IS NULL OR device = ?) ORDER BY COALESCE(time, received) DESC, received DESC, seq DESC LIMIT ?",
            (data.get("device"), data.get("device"), int(data.get("limit") or 50)),
        )
        return {"records": [{k: r[k] for k in r.keys() if r[k] is not None} for r in rows]}

    def message(self, data):
        """Handle one MQTT message from a device."""
        parts = data["topic"].split("/")
        device, kind = parts[1], parts[2] if len(parts) > 2 else ""
        payload = data["payload"]
        if kind == "status":
            online = payload == "online"
            self._device(device)
            self.db.execute("UPDATE devices SET online = ? WHERE device = ?", (online, device))
            if online:
                self._send_pending(device)
                # Also reached when Home Assistant starts: fetch what happened in the meantime right away.
                self._send(device, "get", {"log": {}})
            return {}
        if not payload:
            return {}
        if isinstance(payload, str):
            payload = json.loads(payload)
        self._device(device)
        if kind == "info":
            self.db.execute("UPDATE devices SET name = ? WHERE device = ?", (payload.get("name"), device))
        elif kind == "codes":
            self._on_codes(device, payload["codes"])
        elif kind == "result":
            self._on_result(device, payload)
        elif kind == "log":
            return self._on_log(device, payload)
        elif kind == "" and "users" in payload:
            self._on_read_back(device, payload["users"])
        else:
            return {"unchanged": True}
        return {}

    # ---- helpers

    def _code(self, code_id):
        row = self.db.execute("SELECT * FROM codes WHERE id = ?", (int(code_id or 0),)).fetchone()
        if row is None:
            raise UserError(f"There is no code number {code_id}.")
        return row

    def _device(self, device):
        self.db.execute("INSERT OR IGNORE INTO devices (device) VALUES (?)", (device,))

    def _new_pin(self, kind, length):
        if not 4 <= length <= 12:
            raise UserError("The length must be 4 to 12 digits.")
        keys = GUEST_KEYS if kind == "guest" else "0123456789"
        for _ in range(1000):
            pin = "".join(secrets.choice(keys) for _ in range(length))
            if not self.db.execute("SELECT 1 FROM codes WHERE pin = ?", (pin,)).fetchone():
                return pin
        raise UserError("No free code of this length is left.")

    def _want(self, code_id, device, wanted, revision):
        self._device(device)
        self.db.execute(
            "INSERT INTO targets (code_id, device, wanted, state, revision) VALUES (?, ?, ?, 'pending', ?)"
            " ON CONFLICT (code_id, device) DO UPDATE SET wanted=excluded.wanted, state='pending', error=NULL,"
            " revision=excluded.revision",
            (code_id, device, wanted, revision),
        )
        if self.db.execute("SELECT online FROM devices WHERE device = ?", (device,)).fetchone()["online"]:
            self._send_target(code_id, device)

    def _send(self, device, suffix, payload):
        self.publish.append({"topic": f"{ROOT}/{device}/{suffix}", "payload": json.dumps(payload, ensure_ascii=False)})

    def _send_pending(self, device):
        # Deletions first: they free space and digits that a new code may need.
        for row in self.db.execute(
            "SELECT code_id FROM targets WHERE device = ? AND state = 'pending' ORDER BY wanted, code_id", (device,)
        ).fetchall():
            self._send_target(row["code_id"], device)

    def _send_target(self, code_id, device):
        target = self.db.execute("SELECT * FROM targets WHERE code_id=? AND device=?", (code_id, device)).fetchone()
        request_id = f"{code_id}:{target['revision']}:{target['wanted']}"
        if target["wanted"] == "delete":
            command = {"user": code_id, "user_enabled": False, "pin_code": None}
        else:
            code = self._code(code_id)
            command = {
                "user": code_id,
                "user_enabled": True,
                "pin_code": code["pin"],
                "name": code["name"],
                "type": code["type"],
                "valid_from": code["valid_from"],
                "valid_until": code["valid_until"],
                "max_uses": code["max_uses"],
                "mode": "replace" if target["was_stored"] else "create",
            }
        self._send(device, "set", {"request_id": request_id, "pin_code": command})

    def _on_result(self, device, result):
        try:
            code_id, revision, wanted = str(result.get("request_id")).split(":")
            key = (int(code_id), device, int(revision), wanted)
        except ValueError:
            return  # an answer to somebody else's command
        where = " WHERE code_id = ? AND device = ? AND revision = ? AND wanted = ?"
        if not self.db.execute("SELECT 1 FROM targets" + where, key).fetchone():
            return  # changed again in the meantime
        if not result["ok"]:
            self.db.execute("UPDATE targets SET state='rejected', error=?" + where, (result.get("error"), *key))
        elif wanted == "put":
            self.db.execute("UPDATE targets SET state='stored', was_stored=1, error=NULL" + where, key)
        else:
            self.db.execute("DELETE FROM targets" + where, key)
            self._forget_if_gone(key[0])

    def _forget_if_gone(self, code_id):
        if not self.db.execute("SELECT 1 FROM targets WHERE code_id = ?", (code_id,)).fetchone():
            self.db.execute("DELETE FROM codes WHERE id = ?", (code_id,))

    def _on_codes(self, device, codes):
        self.db.execute("UPDATE devices SET codes = ? WHERE device = ?", (json.dumps(codes), device))
        present = {c["id"] for c in codes}
        # The device lost codes it had confirmed, e.g. it was replaced or erased.
        for row in self.db.execute(
            "SELECT code_id FROM targets WHERE device=? AND wanted='put' AND state='stored'", (device,)
        ).fetchall():
            if row["code_id"] not in present:
                self.db.execute(
                    "UPDATE targets SET state='pending', was_stored=0 WHERE code_id=? AND device=?",
                    (row["code_id"], device),
                )
                self._send_target(row["code_id"], device)

    def _unknown(self, device):
        row = self.db.execute("SELECT codes FROM devices WHERE device = ?", (device,)).fetchone()
        known = {r["code_id"] for r in self.db.execute("SELECT code_id FROM targets WHERE device = ?", (device,))}
        return [c for c in json.loads(row["codes"] if row else "[]") if c["id"] not in known]

    def _on_read_back(self, device, users):
        unknown = {str(c["id"]): c for c in self._unknown(device)}
        for user, state in users.items():
            info, pin = unknown.get(user), state.get("pin_code")
            if info is None or not pin:
                continue
            existing = self.db.execute("SELECT pin FROM codes WHERE id = ?", (info["id"],)).fetchone()
            if existing and existing["pin"] != pin:
                continue  # a different code under the same number; stays listed as unknown
            if self.db.execute("SELECT 1 FROM codes WHERE pin = ? AND id != ?", (pin, info["id"])).fetchone():
                continue
            self.db.execute(
                "INSERT OR IGNORE INTO codes (id, name, type, pin, valid_from, valid_until, max_uses)"
                " VALUES (?,?,?,?,?,?,?)",
                (info["id"], info["name"] or f"Code {user}", info["type"], pin, info.get("valid_from", 0),
                 info.get("valid_until", 0), info.get("max_uses", 0)),
            )
            self.db.execute(
                "INSERT INTO targets (code_id, device, wanted, state, was_stored, revision)"
                " SELECT id, ?, 'put', 'stored', 1, revision FROM codes WHERE id = ?",
                (device, info["id"]),
            )

    def _on_log(self, device, batch):
        now, log_id = int(time.time()), batch["log_id"]
        self.db.executemany(
            "INSERT OR IGNORE INTO log VALUES (?,?,?,?,?,?,?,?,?,?,?)",
            [
                (device, log_id, r["seq"], r["time"] or None, now, r["event_type"], r.get("source"), r.get("id"),
                 r.get("name"), r.get("type"), r.get("length"))
                for r in batch["records"]
            ],
        )
        if batch["lost"]:
            self.db.execute(
                "INSERT OR IGNORE INTO lost VALUES (?,?,?,?,?)", (device, log_id, batch["from"], batch["lost"], now)
            )
        self.db.commit()  # confirmed only once it is really on disk
        self._send(device, "set", {"log_ack": batch["to"], "log_id": log_id})
        return {"lost": batch["lost"], "device": device}

    def summary(self):
        """Everything the dashboard shows. Contains no digits."""
        devices = {
            r["device"]: {"name": r["name"] or r["device"], "online": bool(r["online"]),
                          "unknown_codes": [c["id"] for c in self._unknown(r["device"])],
                          "uses": {c["id"]: c["uses"] for c in json.loads(r["codes"]) if "uses" in c}}
            for r in self.db.execute("SELECT * FROM devices ORDER BY device")
        }
        codes = []
        for c in self.db.execute("SELECT * FROM codes ORDER BY name COLLATE NOCASE"):
            targets = []
            for t in self.db.execute("SELECT * FROM targets WHERE code_id = ? ORDER BY device", (c["id"],)):
                target = {"device": t["device"], "state": t["state"], "wanted": t["wanted"], "error": t["error"]}
                uses = devices[t["device"]]["uses"].get(c["id"])
                if uses is not None:
                    target["uses"] = uses
                targets.append(target)
            codes.append({k: c[k] for k in ("id", "name", "type", "valid_from", "valid_until", "max_uses")}
                         | {"devices": targets})
        for device in devices.values():
            del device["uses"]
        lost = self.db.execute("SELECT COALESCE(SUM(count), 0) AS n FROM lost").fetchone()["n"]
        return {"codes": codes, "devices": devices, "log": self.log({"limit": 30})["records"], "lost_records": lost}


COMMANDS = {
    "save": Store.save, "delete": Store.delete, "show": Store.show, "import": Store.import_codes,
    "forget_device": Store.forget_device, "overview": Store.overview, "log": Store.log, "message": Store.message,
}


def run(path, command, data):
    store = Store(path)
    try:
        result = COMMANDS[command](store, data)
        return {"ok": True, **result, "publish": store.publish, "overview": store.summary()}
    except UserError as err:
        store.db.rollback()
        return {"ok": False, "error": str(err), "publish": []}
    finally:
        store.close()


def main():
    path = os.environ.get("SMARTLOCK_DB") or Path(__file__).with_name("smartlock.db")
    print(json.dumps(run(path, sys.argv[1], json.loads(base64.b64decode(sys.argv[2])))))


if __name__ == "__main__":
    main()
