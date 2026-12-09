#!/usr/bin/env python3
"""Makes test/rrules.txt and test/zones.txt, the answers desk's iCalendar
code is checked against: recurrences from python-dateutil's rrule, zone
offsets from Python's zoneinfo. Run again only to change the cases:
    python3 -m venv /tmp/v && /tmp/v/bin/pip install python-dateutil
    /tmp/v/bin/python test/rrules.py
"""
import os
import random
from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo

from dateutil.rrule import rrulestr

here = os.path.dirname(os.path.abspath(__file__))
rng = random.Random(5545)
ZONES = ["UTC", "Europe/Berlin", "America/New_York", "Asia/Jakarta", "Australia/Sydney", "America/Sao_Paulo"]
DAYS = ["MO", "TU", "WE", "TH", "FR", "SA", "SU"]


def rule():
    freq = rng.choice(["DAILY", "WEEKLY", "WEEKLY", "MONTHLY", "MONTHLY", "YEARLY"])
    parts = [f"FREQ={freq}"]
    if rng.random() < 0.4:
        parts.append(f"INTERVAL={rng.randint(2, 4)}")
    if freq == "WEEKLY" and rng.random() < 0.7:
        parts.append("BYDAY=" + ",".join(sorted(rng.sample(DAYS, rng.randint(1, 3)), key=DAYS.index)))
    if freq == "WEEKLY" and rng.random() < 0.3:
        parts.append("WKST=" + rng.choice(DAYS))
    if freq == "DAILY" and rng.random() < 0.3:
        parts.append("BYDAY=" + ",".join(sorted(rng.sample(DAYS, 5), key=DAYS.index)))
    if freq == "MONTHLY":
        kind = rng.random()
        if kind < 0.3:
            parts.append("BYMONTHDAY=" + ",".join(str(d) for d in sorted(rng.sample(list(range(1, 32)) + [-1, -2], 2))))
        elif kind < 0.6:
            parts.append(f"BYDAY={rng.choice([1, 2, 3, 4, -1, -2])}{rng.choice(DAYS)}")
        elif kind < 0.8:
            parts.append("BYDAY=MO,TU,WE,TH,FR")
            parts.append(f"BYSETPOS={rng.choice([1, -1, 2])}")
    if freq == "YEARLY":
        kind = rng.random()
        if kind < 0.3:
            parts.append(f"BYMONTH={rng.randint(1, 12)}")
            parts.append(f"BYDAY={rng.choice([1, 2, -1])}{rng.choice(DAYS)}")
        elif kind < 0.5:
            parts.append("BYMONTH=" + ",".join(str(m) for m in sorted(rng.sample(range(1, 13), 2))))
        elif kind < 0.6:
            parts.append(f"BYDAY={rng.choice([1, 20, -1])}{rng.choice(DAYS)}")
    end = rng.random()
    if end < 0.35:
        parts.append(f"COUNT={rng.randint(1, 30)}")
    return parts, end


out = []
for _ in range(400):
    zone = rng.choice(ZONES)
    z = ZoneInfo(zone)
    try:
        start = datetime(rng.randint(2019, 2027), rng.randint(1, 12), rng.choice([1, 5, 15, 28, 29, 30, 31]),
                         rng.choice([0, 2, 9, 13, 23]), rng.choice([0, 30]), tzinfo=z)
    except ValueError:
        continue
    parts, end = rule()
    if 0.35 <= end < 0.55:
        until = (start + timedelta(days=rng.randint(10, 900))).astimezone(timezone.utc)
        parts.append("UNTIL=" + until.strftime("%Y%m%dT%H%M%SZ"))
    text = ";".join(parts)
    r = rrulestr(text, dtstart=start)
    window_from = start + timedelta(days=rng.choice([0, 0, 30, 200]))
    window_to = window_from + timedelta(days=rng.choice([60, 400, 1100]))
    values = []
    for d in r:
        if d >= window_to:
            break
        values.append(d)
    # RFC 5545: DTSTART is always the first instance. dateutil leaves it out
    # when the rule doesn't match it; COUNT is then ambiguous, so skip those.
    if start not in values:
        if "COUNT" in text:
            continue
        values.insert(0, start)
    epochs = [int(d.timestamp()) for d in values if window_from <= d < window_to]
    if len(epochs) > 900:
        continue
    dtstart = "DTSTART:" + start.astimezone(timezone.utc).strftime("%Y%m%dT%H%M%SZ") if zone == "UTC" else \
        f"DTSTART;TZID={zone}:" + start.strftime("%Y%m%dT%H%M%S")
    out.append(f"{dtstart}\t{text}\t{int(window_from.timestamp())}\t{int(window_to.timestamp())}\t" + ",".join(map(str, epochs)))
with open(os.path.join(here, "rrules.txt"), "w") as f:
    f.write("# Made by rrules.py from python-dateutil; DTSTART \\t RRULE \\t from \\t to \\t starts\n")
    f.write("\n".join(out) + "\n")

lines = []
for zone in ZONES + ["Europe/London", "America/Los_Angeles", "Pacific/Chatham", "Asia/Kolkata"]:
    z = ZoneInfo(zone)
    for _ in range(150):
        t = rng.randint(0, 2_200_000_000)  # 1970 to 2039: past the files' last transitions.
        lines.append(f"O {zone} {t} {int(datetime.fromtimestamp(t, z).utcoffset().total_seconds())}")
    for year in (2021, 2026, 2035):
        for month in range(1, 13):
            for day in (1, 15, 26, 27, 28, 29, 30, 31):
                for hour in (0, 1, 2, 3):
                    for minute in (0, 30):
                        try:
                            wall = datetime(year, month, day, hour, minute)
                        except ValueError:
                            continue
                        local = int(wall.replace(tzinfo=timezone.utc).timestamp())
                        lines.append(f"L {zone} {local} {int(wall.replace(tzinfo=z).timestamp())}")
with open(os.path.join(here, "zones.txt"), "w") as f:
    f.write("\n".join(lines) + "\n")
print(len(out), "rules,", len(lines), "zone cases")
