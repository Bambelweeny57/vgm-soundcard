"""A screenshot of the touch screen player, as a PNG.

Sends 's' to the board's console (its USB Serial/JTAG port), reads back the screen as the firmware
last drew it (display_screenshot() in src/touch28/display.c) and writes it as a PNG.

    python screenshot.py COM6 player.png [--scale 2]

Needs pyserial (PlatformIO's Python has it). The board keeps playing while it sends.
"""
import argparse
import base64
import re
import struct
import sys
import time
import zlib

import serial


def png(path, w, h, rgb, scale):
    rows = []
    for y in range(h):
        row = rgb[y * w * 3:(y + 1) * w * 3]
        if scale > 1:
            row = b"".join(row[x * 3:x * 3 + 3] * scale for x in range(w))
        rows.extend([b"\0" + row] * scale)
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    ihdr = struct.pack(">IIBBBBB", w * scale, h * scale, 8, 2, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("port")
    ap.add_argument("out")
    ap.add_argument("--scale", type=int, default=1, help="make each pixel this many pixels wide and high")
    a = ap.parse_args()
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = a.port, 115200, 0.5
    s.dtr = s.rts = False  # don't reset the board
    s.open()
    s.reset_input_buffer()
    s.write(b"s")
    size, lines, start = None, [], time.time()
    while time.time() - start < 60:
        line = s.readline().decode("ascii", "replace").strip()
        if size is None:
            if line.startswith("SCREENSHOT "):
                size = tuple(int(v) for v in line.split()[1:3])
        elif line == "END":
            break
        elif re.fullmatch(r"[A-Za-z0-9+/]+=*", line):  # the player's own messages may come in between
            lines.append(line)
    s.close()
    if not size or not lines:
        sys.exit("no screenshot came back (is the touch28 firmware running on that port?)")
    w, h = size
    raw = base64.b64decode("".join(lines))
    if len(raw) != w * h * 2:
        sys.exit(f"got {len(raw)} bytes, wanted {w * h * 2}: try again")
    rgb = bytearray()
    for (v,) in struct.iter_unpack("<H", raw):  # RGB565, little-endian
        r, g, b = v >> 11, v >> 5 & 63, v & 31
        rgb += bytes((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))
    png(a.out, w, h, bytes(rgb), a.scale)
    print(f"{a.out}: {w * a.scale} x {h * a.scale}")


if __name__ == "__main__":
    main()
