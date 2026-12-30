#!/usr/bin/env python3
"""Writes components/door_terminal/web/timezones.json from this computer's time zone database.

The page offers these zones and sends the rules of the chosen one, because ESPHome cannot read time zone texts on the device.
Run it again when a country changes its rules. A rule is [type, month, week, weekday, day, seconds], see core_config.h.
"""

import json
from pathlib import Path
import re
import zoneinfo

OUT = Path(__file__).parents[1] / "components/door_terminal/web/timezones.json"
TIME = r"[+-]?\d+(?::\d+){0,2}"
NAME = r"(?:<[^>]+>|[A-Za-z]+)"
POSIX = re.compile(rf"{NAME}({TIME})(?:{NAME}({TIME})?,([^,]+),([^,]+))?")
SKIP = ("Etc/", "SystemV/", "US/", "Canada/", "Brazil/", "Chile/", "Mexico/")


def seconds(text):
    sign, digits = (-1 if text.startswith("-") else 1), text.lstrip("+-")
    parts = [int(p) for p in digits.split(":")] + [0, 0]
    return sign * (parts[0] * 3600 + parts[1] * 60 + parts[2])


def rule(text):
    day, _, time = text.partition("/")
    at = seconds(time) if time else 7200
    if day[0] == "M":
        month, week, weekday = map(int, day[1:].split("."))
        return [1, month, week, weekday, 0, at]
    return [2, 0, 0, 0, int(day[1:]), at] if day[0] == "J" else [3, 0, 0, 0, int(day), at]


def parse(posix):
    match = POSIX.fullmatch(posix)
    if match is None:
        raise ValueError(f"unknown format: {posix}")
    offset, summer, start, end = match.groups()
    zone = {"offset": seconds(offset)}
    if start:
        zone |= {"summer": seconds(summer) if summer else zone["offset"] - 3600, "start": rule(start), "end": rule(end)}
    return zone


def posix_text(name):
    for folder in zoneinfo.TZPATH:
        path = Path(folder) / name
        if path.is_file():
            return path.read_bytes().rstrip(b"\n").rsplit(b"\n", 1)[1].decode()
    raise FileNotFoundError(name)


def main():
    names = sorted(n for n in zoneinfo.available_timezones() if n == "UTC" or ("/" in n and not n.startswith(SKIP)))
    rules, zones = [], {}
    for name in names:
        zone = parse(posix_text(name))
        if zone not in rules:
            rules.append(zone)
        zones[name] = rules.index(zone)
    OUT.write_text(json.dumps({"rules": rules, "zones": zones}, separators=(",", ":")) + "\n")
    print(f"{len(zones)} zones, {len(rules)} rules")


if __name__ == "__main__":
    main()
