#!/usr/bin/env python3
# Capture ESP32-S3 serial boot log to tools/boot_log.txt (auto-detect COM port).
import os
import re
import sys
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    print("pyserial not found; run via tools\\capture_log.bat")
    sys.exit(2)

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "boot_log.txt")
BAUD = 115200


def find_ports():
    candidates = []
    for p in list_ports.comports():
        vid = (p.vid or 0)
        desc = (p.description or "") + " " + (p.manufacturer or "")
        # ESP32-S3 USB-JTAG (303A), CP210x (10C4), CH340/CH343 (1A86), FTDI (0403)
        score = 0
        if vid == 0x303A:
            score = 100
        elif vid in (0x10C4, 0x1A86, 0x0403):
            score = 80
        elif re.search(r"USB.*(Serial|JTAG|UART|CH34|CP21)", desc, re.I):
            score = 60
        if score:
            candidates.append((score, p.device, desc.strip()))
    candidates.sort(key=lambda x: -x[0])
    return candidates


def main():
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 30.0
    ports = find_ports()
    if not ports:
        print("NO_ESP_PORT")
        print("Available ports:")
        for p in list_ports.comports():
            print(" ", p.device, p.description)
        with open(OUT, "w", encoding="utf-8") as f:
            f.write("NO_ESP_PORT: no ESP32/USB-serial port detected\n")
        return 1

    chosen = sys.argv[2] if len(sys.argv) > 2 else ports[0][1]
    print("Using port:", chosen, "| capturing", seconds, "seconds...")
    ansi = re.compile(r"\x1b\[[0-9;?]*[a-zA-Z]")
    lines = []
    t0 = time.time()
    with serial.Serial(chosen, BAUD, timeout=0.2) as ser:
        ser.reset_input_buffer()
        while time.time() - t0 < seconds:
            try:
                raw = ser.read(4096)
            except serial.SerialException as e:
                lines.append("[SERIAL ERROR] " + str(e))
                break
            if raw:
                txt = ansi.sub("", raw.decode("utf-8", errors="replace"))
                lines.append(txt)
                sys.stdout.write(txt)
                sys.stdout.flush()
    content = "".join(lines)
    with open(OUT, "w", encoding="utf-8") as f:
        f.write(content)
    print("\nSaved:", OUT, "| bytes:", len(content))
    return 0


if __name__ == "__main__":
    sys.exit(main())
