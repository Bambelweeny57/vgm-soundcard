# Spectrum interface

A carrier board that plugs onto the ZX Spectrum's edge connector and holds the sound card: the
ESP32-S3 board on female headers, the PCM5102 DAC and the 3.3 V microSD board soldered in. The
Spectrum talks to the card through two I/O ports. When the Spectrum is switched on or reset, the
card can load a program from the SD card into the Spectrum's RAM and start it, so the card
needs no tape and holds its own software (like a divMMC, but with no RAM or ROM on the card).

Status: design only. GAL logic written and simulated, schematic done, PCB laid out and routed
(not ordered yet). Stage 1 on a breadboard next, see `breadboard.md`. Nothing built yet.

First board: all through-hole, DIP chips in sockets, no pass-through connector.

## How it works

The ESP32 is far too slow to answer within a Z80 bus cycle, so bytes are held in latches both
ways, with flags (a "mailbox").

**Spectrum to card.** `OUT (0x3F),A` writes a byte into U3 (74HCT573). U1 (GAL) opens the latch
for the whole write and sets RXF (byte waiting) when the write ends. The ESP32 reads the byte
through U5/U6 (74HC4050, 5 V to 3.3 V), then raises ACK until RXF goes low.

**Card to Spectrum.** The ESP32 shifts a byte into U4 (74HCT595, 3 pins: SER, SRCLK, RCLK),
then raises TXSET: TXF (reply waiting) is set. `IN A,(0x3F)` reads U4 and clears TXF. The ESP32
watches FULL (TXF or the read still going on) before changing U4, and lowers TXSET again when
FULL is high (each rise of TXSET counts once).

**Status.** `IN A,(0x7F)`: D0 = 1 the card hasn't taken the last byte yet, D1 = 1 a reply is
waiting. D2-D7 are not driven (on a 48K they read the floating bus): mask them off.

```
send:   in a,(0x7F) / and 1 / jr nz,send / ld a,b / out (0x3F),a
recv:   in a,(0x7F) / and 2 / jr z,recv / in a,(0x3F)
```

**Ports.** Decoded on all of A0-A7. 0x3F and 0x7F are the only lower-byte ports with A0-A5 all
high, which keeps clear of the ULA (A0), the 128's AY and memory paging (A1), the ZX Printer
(A2), the Interface 1 (A3, A4) and Kempston joysticks (A5), and they are not divMMC's 0xBF or
the floating 0xFF. They would clash with a Fuller box or a Multiface.

## The loader

While LOAD (from the ESP32) and the BOOT jumper are both on, U2 (GAL) switches the Spectrum's
ROM off (/ROMCS pulled high) and turns every read of 0x0000-0x3FFF into a read of U4. If U4 is
empty, U2 holds the Z80 on /WAIT until the ESP32 puts the next byte in. So the ESP32 feeds the
Z80 its instructions one byte at a time:

| Bytes      | Instruction | Why |
|------------|-------------|-----|
| F3         | `DI`        | (interrupts are already off after a reset) |
| 21 lo hi   | `LD HL,start` | where the program goes |
| 36 nn 23   | `LD (HL),nn` / `INC HL` | once per byte of the program (16 T-states) |
| C3 00 00   | `JP 0000`   | every few thousand bytes: the PC climbs 3 per byte and must stay below 0x4000 |
| C3 lo hi   | `JP entry`  | last: the PC goes into RAM |

The Z80 does all the RAM writes itself, with normal timing, contention and refresh, so this
works the same on a 48K, a 128 or a +2. The ESP32 needs about 1 µs per byte it feeds, so
3 bytes per RAM byte loads 16K in about 0.05-0.1 s.

After the last byte has been taken (FULL low), the ESP32 drops LOAD and the Spectrum's ROM is
back. The loaded program should not call the ROM in its first few hundred T-states.

- **Power-on:** LOAD has a pull-up, so the ROM is off and the Z80 waits at its first fetch while
  the ESP32 boots. The ESP32 reads the whole program into its own RAM first.
- **No stalls while feeding:** the Z80 doesn't refresh the Spectrum's DRAM while it is held on
  /WAIT, so once the first RAM byte has been written, the feed must not stop for more than a
  few hundred microseconds (no SD reads, nothing else on that core).
- **Reset:** the ESP32 watches /RESET (through a spare 4050 channel). When it sees a reset it
  raises LOAD while /RESET is still low and feeds the program again.
- **BOOT jumper removed:** the card never touches /ROMCS or /WAIT; the Spectrum boots normally and
  the ports still work. The ESP32 can also leave LOAD off itself (no program on the SD card).
- The same method can later load snapshots (.sna / .z80) into all 48K.

## GAL logic (`gal/`)

Two GAL22V10s (ATF22V10C; the low-power CQZ is better, a 48K's 7805 has little to spare).
Sources in `gal/src`, built with `gal/tools/cupl.bat` (WinCUPL), and tested with
`gal/tools/galsim.py`, which runs the `.si` test vectors against the `.jed` fuse maps
(WinCUPL's own simulator stops with "could not open: &.abs" here). The VS Code tasks in
`gal/.vscode` do both: open the `gal` folder.

```
cd boards/spectrum/gal/src
cmd /c ..\tools\cupl.bat mailbox.pld
python ..\tools\galsim.py mailbox
```

**U1 `mailbox.pld`** (ports, U3's latch enable, RXF, status bits)

| Pin | Signal | | Pin | Signal |
|----|--------|-|----|--------|
| 1-8 | A0-A7 in | | 14 | ACK in (ESP32) |
| 9 | /IORQ in | | 15 | TXF in (U2) |
| 10 | /RD in | | 16 | LE out (U3 pin 11) |
| 11 | /WR in | | 17 | RXF out (ESP32 via U5) |
| 12 | GND | | 18, 19 | D0, D1 out (status read only) |
| 13 | /RESET in | | 20 | DATARD out (U2: port 0x3F read) |
| | | | 21 | WS (internal) |
| | | | 22, 23 | spare |
| | | | 24 | +5 V |

**U2 `loader.pld`** (U4's output enable, TXF, ROM off, /WAIT)

| Pin | Signal | | Pin | Signal |
|----|--------|-|----|--------|
| 1 | A14 in | | 14 | ROMOFF out (high = ROM off, to Q2) |
| 2 | A15 in | | 15 | /WAIT out (low or released) |
| 3 | /MREQ in | | 16 | /OE out (U4 pin 13) |
| 4 | /RD in | | 17 | TXF out (U1) |
| 5 | LOAD in (ESP32) | | 18 | GOT (internal) |
| 6 | TXSET in (ESP32) | | 19 | FULL out (ESP32 via U5) |
| 7 | DATARD in (U1) | | 20 | ARM (internal) |
| 8 | /RESET in | | 21-23 | spare |
| 9 | BOOTEN in (jumper) | | 24 | +5 V |
| 10, 11, 13 | spare | | 12 | GND |

## ESP32-S3 pins

All the logic is on header P1, in order down the header, and the DAC and SD card are on P2.

| GPIO | P1 pin | Signal | Notes |
|------|--------|--------|-------|
| 4, 5, 6, 7, 15, 16, 17, 18 | 4-11 | D0-D7 in, from U3 via U5/U6 | |
| 8 | 12 | RXF in (via U6) | |
| 3 | 13 | SER out (U4) | 10k pull-down; strapping pin |
| 46 | 14 | ACK out (U1) | 10k pull-down; strapping pin |
| 9 | 15 | FULL in (via U6) | |
| 10 | 16 | /RESET in (via U6) | |
| 11 | 17 | TXSET out (U2) | 10k pull-down |
| 12 | 18 | LOAD out (U2) | 10k pull-up to 3V3 (on at power-on) |
| 13, 14 | 19, 20 | RCLK, SRCLK out (U4) | 10k pull-downs |
| 1, 2, 42 | P2 | DAC BCK, DIN, LCK | the breadboard uses 4, 6, 5 |
| 41, 40, 39, 38 | P2 | SD CLK, MISO, CS, MOSI | the breadboard uses 12, 13, 10, 11 |
| 48 | | LED | as now |
| 0 | | BOOT button | as now |
| 21, 47 | | spare | 45 is a strapping pin, 19 and 20 the OTG USB, 35-37 the PSRAM |

The firmware needs a build option for the card's pins; the breadboard keeps its own.

ESP32 outputs only ever have pull resistors to 3V3 or GND, never to 5 V. 3.3 V is enough for
the GAL and HCT inputs (TTL levels).

## ROM switch-off

On a 48K the edge's /ROMCS reaches the ROM through R33 (680 Ω) from the ULA, so holding it high
takes about 7 mA. A GAL's high output is only promised to be 2.4 V, so it drives a BC547 (Q2,
10k to its base), which turns on a BC327 (Q1, emitter on +5 V, 2.2k from its base to Q2's
collector, 10k base to emitter) whose collector drives /ROMCS. With ROMOFF low, Q1 is fully off.

/WAIT is pulled up on the Spectrum (R29, 10k); U2 pulls it low directly. Another 10k on the card
does no harm.

## Power

- Spectrum +5 V (edge pin A3, underside) supplies the GALs, U3 and U4, and the ESP32 board's
  5V pin through a Schottky diode (1N5817 or 1N5819), so a USB cable plugged into the ESP32
  can't feed the Spectrum. Leave the ESP32 board's IN-OUT pads open (5V pin is an input).
- The ESP32 board's 3V3 supplies U5, U6 (74HC4050 at 3.3 V; their inputs may go to 5 V), the DAC
  and the SD board.
- 100 nF across every chip.

## Parts

| Ref | Part | Qty |
|-----|------|-----|
| U1, U2 | GAL22V10 / ATF22V10C(QZ), DIP-24 | 2 |
| U3 | 74HCT573, DIP-20 | 1 |
| U4 | 74HCT595, DIP-16 | 1 |
| U5, U6 | 74HC4050, DIP-16 | 2 |
| Q1 | BC327 (or 2N3906) PNP | 1 |
| Q2 | BC547 (or 2N3904) NPN | 1 |
| D1 | 1N5817 / 1N5819 Schottky | 1 |
| | 10k resistors | about 12 |
| | 2.2k resistor | 1 |
| | 100 nF ceramic | 6 |
| | 10 µF electrolytic (5 V and 3V3) | 2 |
| | DIP sockets: 2x 24 (narrow, 0.3"), 1x 20, 3x 16 | 6 |
| | 2x28 edge socket, 2.54 mm, straddle mount for a 1.6 mm board, key at pin 5 | 1 |
| | 2x 22-pin female headers for the ESP32 board | 2 |
| | 2-pin header + jumper (BOOT: fitted = load the program at reset) | 1 |
| | PCM5102 DAC board, 3.3 V microSD board | 1 each |

If no 74HCT595 turns up, a second 74HCT573 can be U4 instead, but it needs 8 data pins and a
latch pin from the ESP32 instead of 3, which uses every spare pin.

## Spectrum edge connector

Seen from the back of the Spectrum. A = underside (solder side), B = top (component side).

| Pin | A | B | | Pin | A | B |
|----|---|---|-|----|---|---|
| 1 | A14 | A15 | | 15 | VIDEO | /HALT |
| 2 | A12 | A13 | | 16 | /Y | /MREQ |
| 3 | +5V | D7 | | 17 | V | /IORQ |
| 4 | +9V | NC | | 18 | U | /RD |
| 5 | key | key | | 19 | /BUSRQ | /WR |
| 6 | 0V | D0 | | 20 | /RESET | -5V |
| 7 | 0V | D1 | | 21 | A7 | /WAIT |
| 8 | /CK | D2 | | 22 | A6 | +12V |
| 9 | A0 | D6 | | 23 | A5 | 12VAC |
| 10 | A1 | D5 | | 24 | A4 | /M1 |
| 11 | A2 | D3 | | 25 | /ROMCS | /RFSH |
| 12 | A3 | D4 | | 26 | /BUSACK | A8 |
| 13 | /IORQULA | /INT | | 27 | A9 | A10 |
| 14 | 0V | /NMI | | 28 | A11 | NC |

(Checked against the Issue 3B schematic. The 128 and +2 add signals on some of the NC and
voltage pins; this card uses none of them.)

## Schematic (`kicad/`)

KiCad 10 project `kicad/vgm-soundcard.kicad_pro`, one A3 sheet; a PDF copy is next to it.
It is made by `kicad/gen_schematic.py` from a connection table that follows this README: every
pin has a short wire and a net label, power symbol or no-connect flag. `kicad/check_netlist.py`
exports the netlist with kicad-cli and checks every pin against that table (272 pins, all
right; ERC: no errors or warnings). The generator overwrites the schematic, so change the table
and run it again rather than editing the schematic in KiCad.

The GAL22V10 symbol is in the project library `kicad/vgm_soundcard.kicad_sym`.

## PCB (`kicad/`)

100 x 90 mm, two layers, all through-hole. The board lies flat behind the Spectrum, in line
with its PCB: the straddle-mount edge socket J1 sits on the board's top edge, with the B row
(Spectrum top side) on the top copper and the A row on the bottom copper. Position 1
(A14/A15) is on the right, seen from behind the Spectrum.

J1 is 12.7 mm left of the board's centre, so seen from behind the Spectrum the card sits
off-centre towards MIC/EAR: the 9V socket is only about 10 mm past the edge of the case's
expansion slot, MIC is about 32 mm past the other end. Checked against the Issue 3B board
(`zxspectrum_issue3b`): the card ends about 9 mm short of the 9V socket and 8.5 mm short of
MIC.

![PCB, top](kicad/vgm-soundcard-top.png)

Layout, from the edge back:
- U2, U1, U3 (GALs and the 573) along the edge, each under the signals it uses: U2 under
  /ROMCS and /WAIT, U1 under the address and control lines, U3 under the data bus.
- U5, U6 (4050s) and U4 (595) in a second row, above the ESP32's logic pins; Q1, Q2, the BOOT
  jumper and their resistors on the left.
- The ESP32-S3 board on two 22-pin female headers at the back right, USB-C sockets at the right
  edge; three of the pull resistors sit under it (it stands clear on its headers).
- The microSD board on the left, card slot out of the left edge; the PCM5102 DAC at the back
  left, its jack out of the back edge. Both are drawn as the whole module (outline, pin names,
  overhangs), from their measured sizes.
- Every part except the DAC and SD boards is on the 0.1" grid of the edge connector's pads.

Rules: tracks 0.3 mm, power (+5V, GND, +3V3, ESP_5V) 0.6 mm, clearance 0.3 mm everywhere; no
vias within 9.5 mm of the board edge along the connector, no copper within 0.5 mm of any
edge; GND poured on both sides and stitched with vias on a 5 mm grid. Freerouting necks the
odd track down to 0.225 mm between pins (minimum allowed: 0.2 mm).

Made by scripts, run with KiCad's Python (`C:/Program Files/KiCad/10.0/bin/python.exe`):
1. `gen_pcb.py` builds the board from the schematic's netlist with the parts where its PLACE
   table says, writes the project footprint library `vgm_soundcard.pretty` (edge socket, DAC
   and SD boards) and renders `vgm-soundcard-top.png`.
2. `route_pcb.py` sets the net classes, draws a short straight stub down from every edge
   connector pad (so the tracks leave it straight and side by side), routes with Freerouting
   (needs Java 25), then tidies the result: trims stub ends the router didn't use, squares off
   tracks that double back, straightens staircases into one straight or one straight-plus-45
   run where clearance allows, and cuts square corners to 45 degrees. Then it pours GND, adds
   the stitching vias, runs DRC and renders both sides. `--tracks-from other.kicad_pcb`
   copies an earlier routing instead, after changes that move no pads.
   `gen_pcb.py --signature` only (re)places the signature on the back of the routed board: the
   Submeson Brain logo (as on the ZXEightyZON) with the name, rev and designer, between the
   ESP32's header rows. It clears the stitching vias from under it, refills and runs DRC.
3. `export_fab.py` writes the Gerber and drill files and zips them:
   `kicad/fab/vgm-soundcard-gerbers.zip`.

DRC: no errors; only a few small GND fill islands on pads that also have a track. The board
matches the schematic (KiCad's parity check is clean).

Before ordering: check the edge socket bought against the footprint (pad pitch and the gap for
a 1.6 mm board; position 28 is only 3 mm from the board's left edge, so the socket's end, and
any mounting ears, may stick out past it), and print the top layer 1:1 to check the ESP32, DAC
and SD boards against it.
