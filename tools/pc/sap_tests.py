"""Checks the SAP player's D, S and R modes (src/sap.cpp) with hand-assembled test tunes whose pitch
is known exactly, rendered by build/pc/saprender.exe (build it first: tools/pc/README.md).

    "C:/Program Files/FreeCAD 1.0/bin/python.exe" tools/pc/sap_tests.py

(any Python with numpy). Writes the tunes and their WAVs to build/pc/sap/test and fails if a
pitch is more than 0.1 % out.
"""
import os
import subprocess
import sys
import wave

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "build", "pc", "sap", "test")
RENDER = os.path.join(ROOT, "build", "pc", "saprender.exe")
TESTS = []  # (name, expected Hz)


def sap(name, typ, init, player, code, hz, tags=""):
    hdr = f'SAP\r\nNAME "{name}"\r\nTYPE {typ}\r\nINIT {init:04X}\r\n' + \
        (f"PLAYER {player:04X}\r\n" if player else "") + tags + "TIME 00:04.00\r\n"
    data = bytearray(hdr.encode()) + b"\xff\xff"
    for org, b in code:
        data += bytes([org & 255, org >> 8, (org + len(b) - 1) & 255, (org + len(b) - 1) >> 8]) + bytes(b)
    open(os.path.join(OUT, name + ".sap"), "wb").write(data)
    TESTS.append((name, hz))


def regs(name, frames, hz, tags="", marker=False):
    """A type R tune: frames is a list of 9-byte (18 with STEREO) register sets."""
    hdr = f'SAP\r\nNAME "{name}"\r\nTYPE R\r\n' + tags + "TIME 00:04.00\r\n"
    data = bytearray(hdr.encode()) + (b"\xff\xff" if marker else b"")
    for f in frames:
        data += bytes(f)
    open(os.path.join(OUT, name + ".sap"), "wb").write(data)
    TESTS.append((name, hz))


def pitch(path):
    w = wave.open(path)
    r = w.getframerate()
    d = np.frombuffer(w.readframes(w.getnframes()), np.int16).reshape(-1, 2)[:, 0].astype(float)[r // 2:]
    s = np.abs(np.fft.rfft(d * np.hanning(len(d))))
    f = np.fft.rfftfreq(len(d), 1 / r)
    s[f < 10] = 0
    i = int(np.argmax(s))
    a, b, c = s[i - 1], s[i], s[i + 1]
    return f[i] + 0.5 * (a - c) / (a - 2 * b + c) * (f[1] - f[0])


def main():
    os.makedirs(OUT, exist_ok=True)
    # D1: square wave from a WSYNC loop, 8 lines high, 8 lines low: 1773447 / (16 * 114) = 972.3 Hz.
    # PLAYER clobbers A, X, Y every frame: the main loop only survives if they are restored.
    d1 = [0xA9,0x00, 0x8D,0x08,0xD2,
          0xA0,0x08, 0x8D,0x0A,0xD4, 0x88, 0xD0,0xFA,      # 2005: LDY #8; STA WSYNC; DEY; BNE
          0xA9,0x1F, 0x8D,0x01,0xD2,
          0xA0,0x08, 0x8D,0x0A,0xD4, 0x88, 0xD0,0xFA,
          0xA9,0x10, 0x8D,0x01,0xD2,
          0x4C,0x05,0x20]
    sap("D1 wsync", "D", 0x2000, 0x2100, [(0x2000, d1), (0x2100, [0xA9,0x00, 0xA0,0x00, 0xA2,0x00, 0x60])], 1773447 / (16 * 114))

    # D2: cycle-counted loop, 2017 CPU cycles a period: with ANTIC's refresh (105 of 114 cycles a line)
    # 1773447 / (2017 * 114 / 105) = 809.8 Hz (879.2 Hz without).
    d2 = [0xA2,0xC8, 0xCA, 0xD0,0xFD, 0xA9,0x1F, 0x8D,0x01,0xD2,
          0xA2,0xC8, 0xCA, 0xD0,0xFD, 0xA9,0x10, 0x8D,0x01,0xD2,
          0x4C,0x00,0x20]
    sap("D2 cycles", "D", 0x2000, 0, [(0x2000, d2)], 1773447 / (2017 * 114 / 105))

    # D3: POKEY timer 1 interrupt, AUDF1 = 99 at 64 kHz: (99 + 1) * 28 = 2800 cycles, 633.4 Hz;
    # the handler flips channel 2's level: a square at 316.7 Hz.
    h = 0x2080
    d3 = [0x78, 0xA9,0x00, 0x8D,0x08,0xD2, 0xA9,0x63, 0x8D,0x00,0xD2, 0xA9,0x00, 0x8D,0x01,0xD2,
          0x8D,0x0E,0xD2, 0xA9,0x01, 0x8D,0x0E,0xD2, 0x8D,0x09,0xD2,
          0xA9,h & 255, 0x8D,0xFE,0xFF, 0xA9,h >> 8, 0x8D,0xFF,0xFF, 0x58]
    d3 += [0x4C, (0x2000 + len(d3)) & 255, (0x2000 + len(d3)) >> 8]      # JMP to itself
    hd = [0x48, 0xA9,0x00, 0x8D,0x0E,0xD2, 0xA9,0x01, 0x8D,0x0E,0xD2,
          0xA5,0x80, 0x49,0x0F, 0x85,0x80, 0x09,0x10, 0x8D,0x03,0xD2, 0x68, 0x40]
    sap("D3 irq", "D", 0x2000, 0, [(0x2000, d3), (h, hd)], 1773447 / 2800 / 2)

    # S1: the main loop sets 0x45 = 1 and waits for the count to reach 0 (every FASTPLAY lines,
    # 78 for type S), then flips channel 1: a square of 2 x 78 lines, 1773447 / (156 * 114) = 99.7 Hz.
    s1 = [0xA9,0x01, 0x85,0x45, 0xA5,0x45, 0xD0,0xFC,
          0xA5,0x80, 0x49,0x0F, 0x85,0x80, 0x09,0x10, 0x8D,0x01,0xD2,
          0x4C,0x00,0x20]
    # D4, D5: the D1 loop, but sounding through the console speaker (CONSOL bit 3) and COVOX
    # (0xD600, left); the POKEY is silent.
    def square(hi, lo, addr):
        return [0xA0,0x08, 0x8D,0x0A,0xD4, 0x88, 0xD0,0xFA, 0xA9,hi, 0x8D,addr & 255,addr >> 8,
                0xA0,0x08, 0x8D,0x0A,0xD4, 0x88, 0xD0,0xFA, 0xA9,lo, 0x8D,addr & 255,addr >> 8,
                0x4C,0x00,0x20]
    sap("D4 speaker", "D", 0x2000, 0, [(0x2000, square(0x08, 0x00, 0xD01F))], 1773447 / (16 * 114))
    sap("D5 covox", "D", 0x2000, 0, [(0x2000, square(0xF0, 0x10, 0xD600))], 1773447 / (16 * 114),
        "COVOX D600\r\n")

    sap("S1 frames", "S", 0x2000, 0, [(0x2000, s1)], 1773447 / (2 * 78 * 114))

    # R1: AUDF1 0x3F, AUDC1 0xAF (pure tone, volume 15) every frame, no 0xFF 0xFF: a square of
    # 2 x 64 x 28 cycles. R2: AUDC1 volume-only, 15 and 0 in turn every 78 lines (FASTPLAY), after an
    # 0xFF 0xFF: 99.7 Hz as S1. R3: R2's frames on the left POKEY, R1's tone on the right (STEREO:
    # left first), so the left channel's pitch shows the order.
    tone = [0x3F, 0xAF, 0, 0, 0, 0, 0, 0, 0]
    flip = [[0, 0x1F, 0, 0, 0, 0, 0, 0, 0], [0, 0x10, 0, 0, 0, 0, 0, 0, 0]]
    n = int(4 * 1773447 / (78 * 114)) + 2
    regs("R1 tone", [tone] * 250, 1773447 / (2 * 64 * 28))
    regs("R2 frames", [flip[i & 1] for i in range(n)], 1773447 / (2 * 78 * 114), "FASTPLAY 78\r\n", True)
    regs("R3 stereo", [flip[i & 1] + tone for i in range(n)], 1773447 / (2 * 78 * 114),
         "STEREO\r\nFASTPLAY 78\r\n")

    bad = 0
    for name, hz in TESTS:
        wav = os.path.join(OUT, name + ".wav")
        r = subprocess.run([RENDER, os.path.join(OUT, name + ".sap"), wav], capture_output=True, text=True)
        if r.returncode or "stopped" in r.stdout:
            print(f"{name}: render failed\n{r.stdout}")
            bad += 1
            continue
        got = pitch(wav)
        ok = abs(got / hz - 1) < 0.001
        bad += not ok
        print(f"{name:10} expected {hz:8.2f} Hz, got {got:8.2f} Hz  {'ok' if ok else 'WRONG'}")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
