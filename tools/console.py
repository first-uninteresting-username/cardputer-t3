#!/usr/bin/env python3
"""Drives the `debug` build over USB.

usage: console.py [-p port] command...
Commands go to src/debug.h, e.g. "stat", "key enter", "type hello". Extras handled here:
"shot FILE" saves the screen as a PNG, "wait SECONDS" pauses, "log SECONDS" prints output.
"""
import base64
import sys
import time

import serial

args = sys.argv[1:]
port = "/dev/ttyACM0"
if args[:1] == ["-p"]:
    port, args = args[1], args[2:]
s = serial.Serial(None, 115200, timeout=0.2, write_timeout=5)
s.port = port
# Leave DTR and RTS alone: lowering them one by one resets the device.
s.open()


def read(until, seconds=5):
    out, end = [], time.time() + seconds
    while time.time() < end:
        line = s.readline().decode(errors="replace").strip()
        if line:
            out.append(line)
            if line.startswith(until):
                return out
    raise SystemExit("no answer: " + " | ".join(out[-5:]))


for a in args:
    if a.startswith("wait "):
        time.sleep(float(a[5:]))
    elif a.startswith("log "):
        end = time.time() + float(a[4:])
        while time.time() < end:
            line = s.readline().decode(errors="replace").rstrip()
            if line:
                print(line)
    elif a.startswith("shot "):
        from PIL import Image

        s.write(b"shot\n")
        rows = read("END", 8)
        rows = rows[next(i for i, r in enumerate(rows) if r.startswith("SHOT")) + 1 : -1]
        raw = b"".join(base64.b64decode(r) for r in rows)
        rgb = bytes(
            v for p in raw for v in ((p >> 5) * 255 // 7, (p >> 2 & 7) * 255 // 7, (p & 3) * 85)
        )
        Image.frombytes("RGB", (240, 135), rgb).resize((960, 540), 0).save(a[5:])
    else:
        s.write((a + "\n").encode())
        print(read(("OK", "STAT"))[-1])
