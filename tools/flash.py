#!/usr/bin/env python3
"""Installs a firmware through a running Launcher (3.x) over USB, leaving Launcher in place.

usage: flash.py firmware.bin [port]
If another firmware is running, reset the device and press Enter on its keyboard during the
Launcher banner first; this script then waits for the Launcher console.
"""
import sys
import time

import serial

data = open(sys.argv[1], "rb").read()
port = sys.argv[2] if len(sys.argv) > 2 else "/dev/ttyACM0"
if data[:1] != b"\xe9":
    sys.exit("Not an ESP32 app image")
s = serial.Serial(port, 115200, timeout=0.2)


def lines(seconds):
    end = time.time() + seconds
    while time.time() < end:
        line = s.readline().decode(errors="replace").strip()
        if line:
            yield line


s.reset_input_buffer()
s.write(b"partitions\n")
if not any("Partition table" in l for l in lines(5)):
    sys.exit("The Launcher console did not answer")
s.reset_input_buffer()
s.write(f"flash overwrite T3Code {len(data)}\n".encode())
for l in lines(20):
    if l.startswith("ERR"):
        sys.exit(l)
    if l.startswith("READY"):
        break
else:
    sys.exit("The Launcher did not get ready")
for at in range(0, len(data), 2048):
    s.write(data[at : at + 2048])
    for l in lines(10):
        if l.startswith("ERR"):
            sys.exit(l)
        if l.startswith("ACK") and int(l[4:].split("/")[0]) >= min(at + 2048, len(data)):
            break
    else:
        sys.exit(f"No answer after {at} bytes")
for l in lines(15):
    if l.startswith(("OK flashed", "ERR")):
        print(l)
        sys.exit(0 if l.startswith("OK") else 1)
sys.exit("No final answer from the Launcher")
