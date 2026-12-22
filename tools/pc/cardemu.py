"""The Spectrum card, emulated on the PC: ZEsarUX is the Spectrum, the tunes play through the
PC's speakers. See tools/pc/README.md.

    python tools/pc/cardemu.py [--sd vgm] [--no-loader]

It starts ZEsarUX (a 128K) and works with it over its remote protocol (ZRCP):
- the loader: after every reset, boards/spectrum/z80/menu.bin is put in RAM at 0x8000 and run;
- ports 0x3F and 0x7F are answered by breakpoint actions inside ZEsarUX (see ACTIONS), so the
  Spectrum runs at full speed. Replies go into A, so only IN A,(n) works, as the menu uses;
- the commands (boards/spectrum/z80/PROTOCOL.md) work on a folder of the PC (--sd, the repo's vgm/ by
  default) as if it were the SD card, and tunes play through tools/pc/vgmstream.exe, which runs
  the firmware's own engine.
"""
import argparse
import ctypes
import gzip
import os
import re
import socket
import subprocess
import sys
import threading
import time
import unicodedata
from ctypes import wintypes

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ZESARUX = os.environ.get("ZESARUX", "D:/Github/Tools/zesarux/ZEsarUX_windows-13.0/zesarux.exe")
VGMSTREAM = os.path.join(ROOT, "build", "pc", "vgmstream.exe")
MENU = os.path.join(ROOT, "boards", "spectrum", "z80", "menu.bin")
MENU_AT = 0x8000
VERSION = 1
NAME = "VGM sound card (emulated)"
LOOPS = 1                       # as the firmware
MUTE = False                    # --mute: play at volume 0 (for tests)

# ---------------------------------------------------------------- sound: Windows waveOut

class WAVEFORMATEX(ctypes.Structure):
    _fields_ = [("wFormatTag", wintypes.WORD), ("nChannels", wintypes.WORD),
                ("nSamplesPerSec", wintypes.DWORD), ("nAvgBytesPerSec", wintypes.DWORD),
                ("nBlockAlign", wintypes.WORD), ("wBitsPerSample", wintypes.WORD),
                ("cbSize", wintypes.WORD)]

class WAVEHDR(ctypes.Structure):
    pass
WAVEHDR._fields_ = [("lpData", ctypes.c_void_p), ("dwBufferLength", wintypes.DWORD),
                    ("dwBytesRecorded", wintypes.DWORD), ("dwUser", ctypes.c_size_t),
                    ("dwFlags", wintypes.DWORD), ("dwLoops", wintypes.DWORD),
                    ("lpNext", ctypes.c_void_p), ("reserved", ctypes.c_size_t)]

class MMTIME(ctypes.Structure):
    _fields_ = [("wType", wintypes.UINT), ("sample", wintypes.DWORD), ("pad", wintypes.DWORD)]

WHDR_DONE = 1
TIME_SAMPLES = 2
winmm = ctypes.windll.winmm
winmm.waveOutOpen.argtypes = [ctypes.POINTER(ctypes.c_void_p), wintypes.UINT,
                              ctypes.POINTER(WAVEFORMATEX), ctypes.c_size_t, ctypes.c_size_t,
                              wintypes.DWORD]
for f in ("waveOutPrepareHeader", "waveOutUnprepareHeader", "waveOutWrite"):
    getattr(winmm, f).argtypes = [ctypes.c_void_p, ctypes.POINTER(WAVEHDR), wintypes.UINT]
winmm.waveOutReset.argtypes = [ctypes.c_void_p]
winmm.waveOutSetVolume.argtypes = [ctypes.c_void_p, wintypes.DWORD]
winmm.waveOutClose.argtypes = [ctypes.c_void_p]
winmm.waveOutGetPosition.argtypes = [ctypes.c_void_p, ctypes.POINTER(MMTIME), wintypes.UINT]


class Tune:
    """One tune playing: vgmstream's output fed to waveOut by a thread."""
    BUFFERS, FRAMES = 8, 4096

    def __init__(self, vgm):
        self.proc = subprocess.Popen([VGMSTREAM, str(LOOPS)], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        threading.Thread(target=self._feed_input, args=(vgm,), daemon=True).start()
        rate, _, chips = self.proc.stdout.readline().decode(errors="replace").strip().partition(" ")
        self.rate = int(rate or 0)
        self.chips = chips
        self.ok = self.rate > 0
        self.finished = not self.ok
        self.stopping = False
        if not self.ok:
            self.proc.kill()
            return
        fmt = WAVEFORMATEX(1, 2, self.rate, self.rate * 4, 4, 16, 0)
        self.wave = ctypes.c_void_p()
        if winmm.waveOutOpen(ctypes.byref(self.wave), 0xFFFFFFFF, ctypes.byref(fmt), 0, 0, 0):
            raise RuntimeError("can't open the sound output at %d Hz" % self.rate)
        # Windows keeps this volume for Python in the Volume Mixer, so a muted test run
        # would leave every later run silent: always set it, to 0 or full.
        winmm.waveOutSetVolume(self.wave, 0 if MUTE else 0xFFFFFFFF)
        self.thread = threading.Thread(target=self._play, daemon=True)
        self.thread.start()

    def _feed_input(self, vgm):
        try:
            self.proc.stdin.write(vgm)
            self.proc.stdin.close()
        except OSError:
            pass

    def _play(self):
        size = self.FRAMES * 4
        bufs = [ctypes.create_string_buffer(size) for _ in range(self.BUFFERS)]
        hdrs = [WAVEHDR() for _ in range(self.BUFFERS)]
        used = [False] * self.BUFFERS
        i = 0
        while not self.stopping:
            h = hdrs[i]
            while used[i] and not h.dwFlags & WHDR_DONE:
                if self.stopping:
                    break
                time.sleep(0.005)
            if self.stopping:
                break
            if used[i]:
                winmm.waveOutUnprepareHeader(self.wave, ctypes.byref(h), ctypes.sizeof(h))
            data = self.proc.stdout.read(size)
            if not data:
                break
            ctypes.memmove(bufs[i], data, len(data))
            h.lpData = ctypes.cast(bufs[i], ctypes.c_void_p)
            h.dwBufferLength = len(data)
            h.dwFlags = 0
            winmm.waveOutPrepareHeader(self.wave, ctypes.byref(h), ctypes.sizeof(h))
            winmm.waveOutWrite(self.wave, ctypes.byref(h), ctypes.sizeof(h))
            used[i] = True
            i = (i + 1) % self.BUFFERS
        # the end of the tune: let the last buffers play out
        while not self.stopping and not all(not u or h.dwFlags & WHDR_DONE for u, h in zip(used, hdrs)):
            time.sleep(0.01)
        winmm.waveOutReset(self.wave)
        for u, h in zip(used, hdrs):
            if u:
                winmm.waveOutUnprepareHeader(self.wave, ctypes.byref(h), ctypes.sizeof(h))
        winmm.waveOutClose(self.wave)
        self.finished = True

    def seconds(self):
        if not self.ok or self.finished:
            return 0
        t = MMTIME(TIME_SAMPLES, 0, 0)
        winmm.waveOutGetPosition(self.wave, ctypes.byref(t), ctypes.sizeof(t))
        return t.sample // self.rate

    def stop(self):
        if not self.ok:
            return
        self.stopping = True
        winmm.waveOutReset(self.wave)
        self.proc.kill()
        self.thread.join(2)

# ---------------------------------------------------------------- the card

def ascii_text(s, size):
    """What the Spectrum can show: plain ASCII, at most size characters."""
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode()
    s = "".join(c if 32 <= ord(c) < 127 else "?" for c in s)
    return s[:size]


def string(s):
    b = s.encode("ascii")
    return bytes([len(b)]) + b


def read_vgm(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    return data


def gd3_title(vgm):
    """The GD3 tag's English track name, or None."""
    if len(vgm) < 0x18:
        return None
    off = int.from_bytes(vgm[0x14:0x18], "little")
    at = 0x14 + off
    if not off or vgm[at:at + 4] != b"Gd3 ":
        return None
    size = int.from_bytes(vgm[at + 8:at + 12], "little")
    text = vgm[at + 12:at + 12 + size].decode("utf-16-le", errors="replace")
    name = text.split("\0")[0].strip()
    return name or None


def tune_seconds(vgm):
    total = int.from_bytes(vgm[0x18:0x1C], "little")
    loop = int.from_bytes(vgm[0x20:0x24], "little")
    return (total + LOOPS * loop) // 44100


class Card:
    ARGS = {ord("E"): 2, ord("D"): 2, ord("P"): 2}

    def __init__(self, sd, raw=False):
        self.sd = os.path.abspath(sd)
        self.raw = raw              # --bytes: print what arrives, answer nothing
        self.run_n = self.run_bad = self.run_prev = 0
        self.run_start = self.run_last = 0.0
        self.replies = bytearray()
        self.command = bytearray()
        self.exiting = False        # the menu said it is going to BASIC: the next start of the ROM isn't a reset
        self.tune = None
        self.seq = 0
        self.playing_from = None    # (folder, index) of the tune playing, for the next one
        self.title, self.chips, self.length = "", "", 0
        self.reset()

    def reset(self):
        self.folder = ""            # relative to sd, "" = the root
        self.command.clear()
        self.replies.clear()

    def entries(self, folder):
        """Sub-folders first, then .vgm / .vgz files, each sorted by name."""
        path = os.path.join(self.sd, folder)
        try:
            names = os.listdir(path)
        except OSError:
            return []
        dirs = sorted((n for n in names if os.path.isdir(os.path.join(path, n))
                       and not n.startswith(".")), key=str.lower)
        files = sorted((n for n in names if n.lower().endswith((".vgm", ".vgz"))
                        and os.path.isfile(os.path.join(path, n))), key=str.lower)
        return [(1, n) for n in dirs] + [(0, n) for n in files]

    def log(self, text):
        print(text, flush=True)

    # one byte from the Spectrum
    def receive(self, b):
        if self.raw:
            self.raw_byte(b)
            return
        self.command.append(b)
        need = self.ARGS.get(self.command[0], 0)
        if len(self.command) < 1 + need:
            return
        cmd, args = chr(self.command[0]), bytes(self.command[1:])
        self.command.clear()
        n = int.from_bytes(args, "little") if args else 0
        handler = getattr(self, "cmd_" + cmd, None)
        if handler:
            handler(n)
        else:
            self.log("unknown command 0x%02X" % ord(cmd))

    def raw_byte(self, b):
        """--bytes, like the stage 1 firmware: the first bytes of a run one by one, then a count."""
        now = time.time()
        if now - self.run_last > 0.5:
            self.end_run()
            self.run_n = self.run_bad = 0
            self.run_start = now
        elif b != (self.run_prev + 1) & 0xFF:
            self.run_bad += 1
        self.run_last, self.run_prev = now, b
        self.run_n += 1
        if self.run_n <= 16:
            self.log("  0x%02X  %3d  %s" % (b, b, repr(chr(b)) if 32 <= b < 127 else ""))

    def end_run(self):
        if getattr(self, "run_n", 0) > 16:
            secs = self.run_last - self.run_start
            self.log("Run of %d bytes in %.1f s (%.0f bytes/s), %d out of sequence"
                     % (self.run_n, secs, self.run_n / secs if secs else 0, self.run_bad))
        self.run_n = 0

    def reply(self, data):
        self.replies += data

    def cmd_H(self, _):
        self.log("H  hello")
        self.reset()
        self.reply(bytes([VERSION]) + string(ascii_text(NAME, 32)))

    def cmd_C(self, _):
        n = len(self.entries(self.folder))
        path = "/" + self.folder.replace(os.sep, "/")
        if len(path) > 32:
            path = "..." + path[-29:]
        self.log("C  %s: %d entries" % (path, n))
        self.reply(n.to_bytes(2, "little") + string(ascii_text(path, 32)))

    def cmd_E(self, n):
        e = self.entries(self.folder)
        if n >= len(e):
            self.reply(b"\xff\x00")
            return
        kind, name = e[n]
        if kind:
            text = ascii_text(name, 30) + "/"
        else:
            text = ascii_text(os.path.splitext(name)[0], 31)
        self.reply(bytes([kind]) + string(text))

    def cmd_D(self, n):
        if n == 0xFFFF:
            if not self.folder:
                self.reply(b"\x01\x00\x00")
                return
            parent, name = os.path.split(self.folder)
            self.folder = parent
            back = [i for i, (k, e) in enumerate(self.entries(parent)) if k and e == name]
            self.log("D  up to /%s" % parent.replace(os.sep, "/"))
            self.reply(b"\x00" + (back[0] if back else 0).to_bytes(2, "little"))
            return
        e = self.entries(self.folder)
        if n >= len(e) or not e[n][0]:
            self.reply(b"\x01\x00\x00")
            return
        self.folder = os.path.join(self.folder, e[n][1])
        self.log("D  into /%s" % self.folder.replace(os.sep, "/"))
        self.reply(b"\x00\x00\x00")

    def play(self, folder, n):
        e = self.entries(folder)
        if n >= len(e) or e[n][0]:
            return False
        path = os.path.join(self.sd, folder, e[n][1])
        self.stop()
        try:
            vgm = read_vgm(path)
            tune = Tune(vgm)
        except (OSError, RuntimeError) as err:
            self.log("   can't play %s: %s" % (e[n][1], err))
            return False
        if not tune.ok:
            self.log("   nothing the engine can play in %s" % e[n][1])
            return False
        self.tune = tune
        self.seq = (self.seq + 1) & 0xFF
        self.playing_from = (folder, n)
        self.title = gd3_title(vgm) or os.path.splitext(e[n][1])[0]
        self.chips = tune.chips
        self.length = tune_seconds(vgm)
        self.log("   playing %s (%s, %d:%02d)" % (self.title, self.chips, *divmod(self.length, 60)))
        return True

    def stop(self):
        if self.tune:
            self.tune.stop()
            self.tune = None

    def cmd_P(self, n):
        self.log("P  %d" % n)
        self.reply(b"\x00" if self.play(self.folder, n) else b"\x01")

    def cmd_S(self, _):
        self.log("S  stop")
        self.stop()
        self.playing_from = None
        self.reply(b"\x00")

    def cmd_T(self, _):
        if self.tune and self.tune.finished and self.playing_from:
            folder, n = self.playing_from       # the next tune in the same folder, as the player does
            self.stop()
            if not self.play(folder, n + 1):
                self.playing_from = None
        playing = 1 if self.tune and not self.tune.finished else 0
        secs = self.tune.seconds() if playing else 0
        self.reply(bytes([playing, self.seq]) + min(secs, 0xFFFF).to_bytes(2, "little"))

    def cmd_N(self, _):
        self.reply(string(ascii_text(self.title, 32)) + string(ascii_text(self.chips, 25))
                   + min(self.length, 0xFFFF).to_bytes(2, "little"))

    def cmd_B(self, _):
        self.log("B  to BASIC")
        self.exiting = True

# ---------------------------------------------------------------- ZEsarUX

class Zrcp:
    def __init__(self, port):
        for _ in range(100):
            try:
                self.s = socket.create_connection(("127.0.0.1", port), timeout=5)
                break
            except OSError:
                time.sleep(0.2)
        else:
            raise RuntimeError("ZEsarUX's remote protocol isn't answering on port %d" % port)
        self.s.settimeout(None)
        self.lock = threading.Lock()            # one command at a time
        self.read()

    def read(self):
        buf = b""
        while not buf.rstrip().endswith(b">"):
            chunk = self.s.recv(65536)
            if not chunk:
                raise ConnectionError("ZEsarUX closed")
            buf += chunk
        return buf.decode(errors="replace").rsplit("\n", 1)[0]

    def cmd(self, line):
        with self.lock:
            self.s.sendall((line + "\n").encode())
            return self.read()


# The card's mailbox, done by breakpoint actions inside ZEsarUX, so it never stops the Spectrum
# (stopping it, in ZEsarUX's step mode, halves its speed). A 128K's RAM bank 6, which nothing
# here pages in, holds the replies; ZEsarUX's user variables hold the rest:
#   VAR0  replies read by the Spectrum (mod 256)   VAR1  the last byte the Spectrum sent
#   VAR2  bytes sent by the Spectrum (mod 256)     VAR3  resets seen
#   bank 6 +0      replies written by the card (mod 256): a reply is waiting while it isn't VAR0
#   bank 6 +1      bytes taken by the card: busy while it isn't VAR2
#   bank 6 +0x100  the replies, a ring of 256
BANK6 = 6 * 16384               # in ZEsarUX's "Machine RAM" memory zone, and for FPEEK
SPIN = 0x0135                   # JR $ in the 128's ROM 0, where a reset waits for the loader
ACTIONS = [
    ("INFIRED=1 AND PRA&FFH=7FH",
     "set-register A=((BYTE(VAR0)<>FPEEK(18000H))*2)+(BYTE(VAR2)<>FPEEK(18001H))"),
    ("OUTFIRED=1 AND PWA&FFH=3FH", "let VAR1=PWV"),
    ("OUTFIRED=1 AND PWA&FFH=3FH", "let VAR2=BYTE(VAR2+1)"),
    ("INFIRED=1 AND PRA&FFH=3FH", "set-register A=FPEEK(18100H+BYTE(VAR0))"),
    ("INFIRED=1 AND PRA&FFH=3FH", "let VAR0=BYTE(VAR0+1)"),
]
# PC=1, not 0: after a reset ZEsarUX runs the ROM's first instruction (DI) before it checks.
# Count first: the actions run in turn, and once PC has moved the second wouldn't match.
RESET = [("PC=1 AND ROM=0", "let VAR3=BYTE(VAR3+1)"),
         ("PC=1 AND ROM=0", "set-register PC=%XH" % SPIN)]


class Emulator:
    def __init__(self, card, zrcp, menu, loader=True):
        self.card, self.z, self.menu, self.loader = card, zrcp, menu, loader
        self.reset_off_until = 0
        self.refresh = 0
        z = self.z
        z.cmd("enter-cpu-step")
        self.read_count = self.var(0)
        self.taken = self.var(2)
        self.resets = self.var(3)
        self.written = self.read_count
        self.ram(0, [self.written, self.taken])
        z.cmd("enable-breakpoints")
        rules = ACTIONS + (RESET if loader else [])
        for i, (cond, action) in enumerate(rules, 1):
            z.cmd("set-breakpoint %d %s" % (i, cond))
            z.cmd("set-breakpointaction %d %s" % (i, action))
        self.reset_bps = list(range(len(ACTIONS) + 1, len(rules) + 1))
        if loader:
            z.cmd("hard-reset-cpu")
            self.load_menu()
        z.cmd("exit-cpu-step")

    def var(self, n):
        return int(self.z.cmd("evaluate VAR%d" % n).split()[0]) & 0xFF

    def ram(self, offset, data):
        """Write bank 6."""
        self.z.cmd("set-memory-zone 0")
        self.z.cmd("write-memory %d %s" % (BANK6 + offset, " ".join(str(b) for b in data)))
        self.z.cmd("set-memory-zone -1")

    def load_menu(self):
        """What the loader does after a reset: the menu in RAM, then jump to it."""
        self.card.reset()
        self.written = self.var(0)              # drop any reply the old program didn't read
        self.ram(0, [self.written, self.taken])
        self.z.cmd('load-binary "%s" %d 0' % (self.menu.replace("\\", "/"), MENU_AT))
        self.z.cmd("set-register PC=%XH" % MENU_AT)
        self.card.log("Loader: menu in RAM at %04X, started" % MENU_AT)

    def send_replies(self):
        data = self.card.replies
        if not data:
            return
        self.card.replies = bytearray()
        w = self.written
        # the ring may wrap: write it in up to two pieces, then the count, which makes them visible
        first = data[:256 - w]
        self.ram(0x100 + w, first)
        if len(data) > len(first):
            self.ram(0x100, data[len(first):])
        self.written = (w + len(data)) & 0xFF
        self.ram(0, [self.written])

    def poll(self):
        """Take a byte from the Spectrum, and see to a reset. True if something happened."""
        v = int(self.z.cmd("evaluate VAR2+(VAR3*256)").split()[0])
        sent, resets = v & 0xFF, (v >> 8) & 0xFF
        if time.time() > self.refresh:          # the 128's ROM clears bank 6 when it starts: put
            self.ram(0, [self.written, self.taken])     # the counters back now and then
            self.refresh = time.time() + 0.5
        if self.reset_off_until and time.time() > self.reset_off_until:
            for n in self.reset_bps:
                self.z.cmd("enable-breakpoint %d" % n)
            self.reset_off_until = 0
        busy = sent != self.taken
        if busy:                                # first: the menu sends B and jumps to the ROM at once
            b = int(self.z.cmd("evaluate VAR1").split()[0]) & 0xFF
            self.taken = sent
            self.ram(1, [sent])                 # taken: the Spectrum can send the next one
            self.card.receive(b)
            self.send_replies()
        if resets != self.resets:
            self.resets = resets
            if self.card.exiting:               # the menu went to BASIC: let the ROM start this once
                self.card.exiting = False
                for n in self.reset_bps:
                    self.z.cmd("disable-breakpoint %d" % n)
                self.z.cmd("set-register PC=1")
                self.reset_off_until = time.time() + 1
                self.card.log("The ROM is starting")
            else:
                self.card.log("Reset")
                self.load_menu()
            return True
        return busy

    def run(self):
        while True:
            if not self.poll():
                time.sleep(0.002)
                if self.card.raw and self.card.run_n and time.time() - self.card.run_last > 0.5:
                    self.card.end_run()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--sd", default=os.path.join(ROOT, "vgm"), help="the folder that plays the SD card")
    ap.add_argument("--machine", default="128k", help="ZEsarUX machine: a 128K model (128k, P2, P2A41, ...)")
    ap.add_argument("--port", type=int, default=10000, help="ZRCP port")
    ap.add_argument("--menu", default=MENU, help="the program the loader puts in RAM")
    ap.add_argument("--no-loader", action="store_true",
                    help="as with the BOOT jumper off: the Spectrum starts BASIC, load programs from tape")
    ap.add_argument("--bytes", action="store_true",
                    help="only print the bytes that arrive, like the stage 1 firmware (for boards/spectrum/z80/mailbox_test.tap)")
    ap.add_argument("--tape", help="a .tap to load at start (with --no-loader), e.g. boards/spectrum/z80/mailbox_test.tap")
    ap.add_argument("--zesarux", default=ZESARUX)
    ap.add_argument("--no-launch", action="store_true", help="ZEsarUX is already running")
    ap.add_argument("--mute", action="store_true", help="play at volume 0")
    a = ap.parse_args()
    global MUTE
    MUTE = a.mute
    for f, how in ((VGMSTREAM, "build it: see tools/pc/README.md"),
                   (a.menu, "assemble boards/spectrum/z80/menu.asm with sjasmplus")):
        if not os.path.isfile(f):
            sys.exit("%s is missing: %s" % (f, how))

    emu = None
    if not a.no_launch:
        emu = subprocess.Popen([a.zesarux, "--noconfigfile", "--machine", a.machine,
                                "--enable-remoteprotocol", "--remoteprotocol-port", str(a.port)],
                               cwd=os.path.dirname(a.zesarux),
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    card = Card(a.sd, raw=a.bytes)
    try:
        z = Zrcp(a.port)
        e = Emulator(card, z, os.path.abspath(a.menu), loader=not a.no_loader)
        if a.tape:
            z.cmd('smartload "%s"' % os.path.abspath(a.tape).replace("\\", "/"))
        print("Card ready: SD card = %s. Use the Spectrum in the ZEsarUX window; close it to stop."
              % card.sd)
        e.run()
    except (ConnectionError, KeyboardInterrupt):
        pass
    finally:
        card.stop()
        if emu and emu.poll() is None:
            emu.kill()


if __name__ == "__main__":
    main()
