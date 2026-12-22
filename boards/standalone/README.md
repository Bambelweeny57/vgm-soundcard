# Standalone player

The card on its own: an ESP32-S3 DevKitC-1 N16R8 clone, a PCM5102A DAC board and a 3.3 V microSD
board, joined with jumper wires. It plays the tunes in the SD card's top folder one after another,
and the BOOT button picks the filter or skips a tune (see the [main README](../../README.md), "Using it").
This is the `esp32s3` firmware, the default build.

Status: built and playing. Everything below was checked on the real boards.

![The three parts: ESP32-S3 board, PCM5102A DAC board and microSD board](../../docs/parts.jpg)

## The boards

- **ESP32-S3 DevKitC-1 N16R8 clone:** two cores at 240 MHz, 16 MB flash and 8 MB PSRAM. The PSRAM
  holds the unpacked tune and its sample ROMs. GPIO 35-37 are used by the PSRAM: leave them free.
  The RGB LED on GPIO 48 shows the filter and the disco light.
- **PCM5102A I2S DAC board** (the common purple one): line out to an amplifier or sound bar, not to
  a bare speaker.
- **3.3 V microSD board** for SPI: a small one with no regulator or buffer, just the card socket and
  10k pull-ups, powered from the ESP32's 3V3.

## Wiring

| DAC | ESP32-S3 | | SD board | ESP32-S3 |
|---|---|---|---|---|
| SCK | GND, or bridge the jumper (see below) | | 3V3 | 3V3 |
| BCK | GPIO 4 | | CS | GPIO 10 |
| DIN | GPIO 6 | | MOSI | GPIO 11 |
| LCK | GPIO 5 | | CLK | GPIO 12 |
| GND | GND | | MISO | GPIO 13 |
| VIN | 3V3 | | GND | GND |

Both tables follow the order of the pins on the boards. The SD board's square pad is 3V3.

- **DAC solder pads (on the back):** bridge H1, H2 and H4 from the middle to L, and H3 from the middle to H. That sets the normal filter, no de-emphasis, not muted, and I2S format. Out of the box they are all open, and the DAC stays silent.
- **DAC SCK:** must go to GND, so that the PCM5102A makes its own clock. On the board used here, bridging the small solder jumper next to the SCK pin does that (checked with a meter), so the SCK pin needs no wire.
- **Older 5 V SD boards** (with an AMS1117 regulator and a 74VHCT125 buffer) work too, with the same signals, but need 5 V. On this ESP32-S3 board, 5Vin is only an input until the IN-OUT jumper on the front is bridged.
- **LED and BOOT button:** both are on the ESP32-S3 board itself.

## The ESP32-S3 board's USB sockets

Use the USB-C socket marked for serial (COM): it has a CH343 chip behind it, which may need the WCH
driver. If the board isn't detected, hold BOOT, tap RST and let go of BOOT.

The source is in [`src/`](../../src/): `main.c`, `vgmplay.cpp` (the player) and the engine, which
the other boards share.
