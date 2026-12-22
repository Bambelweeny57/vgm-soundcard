# PC tools

`vgmrender.cpp` plays a tune on the PC through the same engine as the firmware (`src/engine.cpp`,
ymfm and our SegaPCM / SN76489). It renders the tune once with one engine part and once with two
(as the firmware splits it over its two cores), checks that both give exactly the same samples,
prints the peak levels of the FM chip, the other chips and the mix, and writes the mix as a WAV
to listen to (without the firmware's filter and automatic level).

The Visual Studio on the user's PC has no C++ headers or Windows SDK, so it is built with Zig
(a self-contained C/C++ compiler: `pip install --target <folder> ziglang`, nothing installed
system-wide):

    zig c++ -O2 -std=c++17 -Icomponents/ymfm -Isrc -o build/pc/vgmrender.exe tools/pc/vgmrender.cpp src/engine.cpp components/ymfm/ymfm_opm.cpp components/ymfm/opm_engine.cpp components/ymfm/opn_engine.cpp components/ymfm/ymfm_ssg.cpp components/ymfm/ymfm_adpcm.cpp

Add `-DPCM_SCALE=1.0f` or `-DPSG_SCALE=...` to try other levels. It reads plain `.vgm`, so unpack
a `.vgz` first (it is gzip). Then:

    build/pc/vgmrender.exe build/pc/afterburner.vgm build/pc/afterburner.wav 60

Results, first minute (or the whole tune if shorter):
- 2026-12-18, After Burner: the YM2151 halves match one chip on all 3.75 million samples; the
  YM2151 peaks at 17844.
- 2026-12-19, with the engine: After Burner the same as before (at most 1 apart, from the SegaPCM
  interpolation's rounding). Mega Drive (YM2612 + SN76489), one part against two: no sample differs.
  Peaks, FM / SN76489 (at PSG_SCALE 1.0, now 0.5) / mix: Sonic 1 Green Hill Zone 14094 / 8558 / 21770, Sonic 2 Emerald Hill Zone
  10670 / 5174 / 14332, Thunder Force IV Stage 1A 7960 / 2925 / 10591, Lemmings Stage 1
  10145 / 4096 / 13884.
- 2026-12-19, Space Harrier (YM2203 + SegaPCM), one part against two: no sample differs. Peaks,
  FM / SegaPCM + SSG: Theme 10016 / 15891, Squilla 9600 / 15337, Wiwi Jumbo 32768 / 16382 (its FM
  is that loud all through).
- 2026-12-19, Neo Geo (YM2610), one part against two: no sample differs. Metal Slug Stage 1 peaks
  at 27777 (ADPCM alone 23476), Last Resort Stage 1 at 11120.

## Atari SAP files (`saprender.cpp`)

Plays one song of a SAP file (POKEY music) through `src/sap.cpp`, as the firmware does, into a WAV
(no filter or automatic level), and checks the noise generators are of maximal length:

    zig c++ -O2 -std=c++17 -Isrc -o build/pc/saprender.exe tools/pc/saprender.cpp src/sap.cpp
    build/pc/saprender.exe "vgm/Pokey/Yoomp (0).sap" build/pc/yoomp0.wav 0

Arguments: in.sap out.wav [song, from 0] [seconds, default the song's TIME].

`sap_tests.py` (any Python with numpy, e.g. FreeCAD's) checks the D and S modes with small
hand-assembled tunes whose pitch is known exactly: a WSYNC loop with a frame interrupt that
clobbers A, X and Y, a cycle-counted loop (right only with ANTIC's refresh cycles), a POKEY
timer interrupt, the type S frame counter, the console speaker and COVOX; and type R (a tone,
frames at FASTPLAY 78 after an 0xFF 0xFF, stereo order). 2026-12-21: all nine within 0.01 %.

`sapcheck.cpp` renders the first song of every SAP file in a list (one path a line) in one
process and says which ones play, stop (and why) or stay silent:

    zig c++ -O2 -std=c++17 -Isrc -o build/pc/sapcheck.exe tools/pc/sapcheck.cpp src/sap.cpp
    build/pc/sapcheck.exe list.txt [seconds]

2026-12-21, all of ASMA (asma.atari.org, version 2025-12-20), 10 s each: every type C (1755),
D (751) and S (7) tune plays; 3809 of 3824 type B (see CLAUDE.md for the 15 that don't).
2026-12-21, Yoomp! (stereo, type B): all 6 songs play without 6502 errors, peaks 8000 to 16000,
about 130x real time on the PC.

`sap2r.cpp` makes a type R file (POKEY registers dump, which ASMA has none of) from any SAP tune,
by playing it and taking registers 0-8 at the end of every frame. Good for B and C tunes; D and
S sample players, timer interrupts, COVOX and the speaker don't survive a dump:

    zig c++ -O2 -std=c++17 -Isrc -o build/pc/sap2r.exe tools/pc/sap2r.cpp src/sap.cpp
    build/pc/sap2r.exe in.sap out.sap [song, from 0] [seconds, default TIME (+5 s if it loops)]

## The emulated Spectrum card (`cardemu.py`)

Runs the Spectrum card on the PC: [ZEsarUX](https://github.com/chernandezba/zesarux) is the
Spectrum (a 128K), and the tunes play through the PC's speakers with the firmware's own engine.
The card's loader, its menu (`boards/spectrum/z80/menu.asm`) and its commands
([`boards/spectrum/z80/PROTOCOL.md`](../../boards/spectrum/z80/PROTOCOL.md)) all work as on the real card, with a
folder of the PC as the SD card (the repo's `vgm/` unless `--sd` says otherwise).

Needs `vgmstream.exe`, the engine as a stream, built like vgmrender:

    zig c++ -O2 -std=c++17 -Icomponents/ymfm -Isrc -o build/pc/vgmstream.exe tools/pc/vgmstream.cpp src/engine.cpp components/ymfm/ymfm_opm.cpp components/ymfm/opm_engine.cpp components/ymfm/opn_engine.cpp components/ymfm/ymfm_ssg.cpp components/ymfm/ymfm_adpcm.cpp

and the menu, assembled with sjasmplus in `boards/spectrum/z80/` (`sjasmplus menu.asm`). Then:

    python tools/pc/cardemu.py

ZEsarUX opens with the menu running: use it with the PC's keyboard (Q/A, ENTER, 0, SPACE; see
PROTOCOL.md). Close ZEsarUX to stop. Reset it (ZEsarUX's menu, or F-key) and the card loads the
menu again, as the real loader does. Other options:

- `--no-loader`: as with the BOOT jumper off, the Spectrum starts on its own. `--tape x.tap` loads
  a tape then.
- `--bytes`: print the bytes that arrive and answer nothing, like the stage 1 firmware. With
  `--no-loader --tape boards/spectrum/z80/mailbox_test.tap` this is the stage 1 test without the hardware.
  Its 64K burst is slow here (each byte is a round trip to this program).
- `--sd <folder>`, `--mute`, `--machine` (another 128K model), `--port` (ZRCP).

How it works: ZEsarUX runs freely, and breakpoint actions inside it answer ports 0x3F and 0x7F
(stopping it for each byte would halve its speed). The bytes the Spectrum sends go into ZEsarUX's
user variables, and the replies into the 128's RAM bank 6, which nothing pages in; this program
polls them over ZEsarUX's remote protocol every 2 ms. After a reset a breakpoint parks the CPU
on a `JR $` in ROM 0 while the menu is put in RAM. The replies go into A, so the Spectrum must
read with `IN A,(n)`.

Tested 2026-12-20, ZEsarUX 13.0: the emulated Spectrum keeps 50 frames a second with a tune
playing; browsing, playing, the time shown, stop, BREAK to the 128's menu and resets all work,
and so does the stage 1 test program with `--bytes`.
