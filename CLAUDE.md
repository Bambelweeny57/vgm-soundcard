# vgm-soundcard – working notes for Claude

The user's idea (2026-12-15): a sound card that plays arcade VGM files (from vgmrips.net) from SD by
emulating the sound chips, with a ZX Spectrum as the controller. `vgm-soundcard` is a working name.
The user's preferences and workflow are in `~/.claude/CLAUDE.md`. Related: TouchDuino
(`D:\Github\Repos\esp32-touchduino`, ESP32-S3 with an SD browser; PlatformIO).

## Hardware (2026-12-16)
- **2x JZK ESP32-S3 DevKitC-1 N16R8** clones: 16 MB flash, 8 MB PSRAM, dual core, two USB-C (COM and
  USB OTG), RGB LED on GPIO 48. GPIO 35-37 are used by the PSRAM: leave them alone. No built-in DAC.
- **PCM5102 I2S DAC** board (VOANZO, 5V supply, line out, not for a bare speaker).
- A stack of microSD boards: SPI (CS, SCK, MOSI, MISO, VCC, GND), AMS1117 3.3V regulator and a
  VHCT125A buffer. VCC needs 5V (3.3V in would leave the card short after the regulator). This
  common design also buffers MISO all the time, so give the board its own SPI bus.
- Plan B: Waveshare RP2350-PiZero, 8 MB PSRAM chip ordered (needs soldering). The user also has a
  Pico VGA Demo Base (SD, VGA, I2S sound).

## Proposed wiring (not built or tested yet)
| DAC | ESP32-S3 | | SD | ESP32-S3 |
|---|---|---|---|---|
| VIN | 5V | | VCC | 5V (has a regulator) |
| GND | GND | | GND | GND |
| SCK | GND | | CS | GPIO 10 |
| BCK | GPIO 4 | | MOSI | GPIO 11 |
| LCK | GPIO 5 | | SCK | GPIO 12 |
| DIN | GPIO 6 | | MISO | GPIO 13 |

- DAC settings, needed: 1 FLT = L, 2 DEMP = L, 3 XSMT = H (not muted), 4 FMT = L (I2S).
  On the user's own board (DAC5/DAC6.jpg, 2026-12-16) all four H/L pads on the back and the SCK
  pad on the front are open, i.e. nothing is set.
  Set them by bridging the pads (middle to H or L), or on the top-edge holes: 1, 2, 4 to G and
  3 to A3V3 (the unlabelled hole after 4). Not both ways at once unless they agree.
- DAC top-edge holes, front view left to right: FLT, DEMP, XSMT, FMT, A3V3, AGND, ROUT, AGND, LOUT.
- ESP32 board jumpers (seen on the user's own board, ESP32-S3-4 to 7.jpg): "IN-OUT" on the front, next
  to pins 11/12, is open. On this type of clone that normally means the 5V pin (printed "5Vin") is an input only (there
  is a diode in the way), so it won't feed the DAC from USB. Measure the 5V pin on USB power; if it is
  well under 5V, bridge IN-OUT. "USB-OTG" on the back is also open: leave it (only for USB host use).
- All the signals used (4, 5, 6, 10-13) are on the same side of the board as 3V3 and 5V. That
  row ends 13, 14, 5Vin, GND at the USB end.
- COM USB socket (the one on the TX/RX side) for flashing and serial.

## Plan
- [ ] Test tone through the DAC (tell the user before flashing)
- [ ] Read a VGM file from SD
- [ ] YM2151-only tune; measure the CPU load (this decides whether the idea is feasible)
- [ ] Add SegaPCM: After Burner
- [ ] Spectrum as the controller. Bus parts only then: 74LVC245 (5V to 3.3V), 74HCT245 (3.3V to 5V),
      GAL for decoding; not the cheap MOSFET level shifters.

## Folders
- `images/`: the user's photos for Claude to look at. Git-ignored (phone photos can hold location data).
- `vgm/`: VGM files. Git-ignored (copyrighted).
