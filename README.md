![VGM Sound Card: arcade, Mega Drive and Neo Geo sound chips emulated on an ESP32-S3](docs/banner.png)

# vgm-soundcard

**Arcade and console game music, played by emulating the original sound chips on a cheap ESP32-S3 board, with an I2S DAC and an SD card reader.**

The card reads [VGM](https://vgmrips.net/wiki/VGM_Specification) files from an SD card. A VGM file is a log of every write a game made to its sound chips, with the timing. The card recreates the chips in software and plays the result at the FM chip's own sample rate. The waveforms in the banner were rendered by the card's own engine.

It also plays Atari 8-bit music: [SAP](https://asap.sourceforge.net/sap-format.html) files, as collected in [ASMA](https://asma.atari.org). A SAP file holds the tune's own 6502 player program, so the card runs it on an emulated 6502 and feeds an emulated POKEY, or two for stereo tunes.

Later, a ZX Spectrum will be the controller: it will list the tunes and pick one, and the card will do the rest.

The same player also runs on a Waveshare ESP32-S3 board with a 2.8" touch screen and speakers, with a file browser and player controls on the screen: see [boards/touch28/README.md](boards/touch28/README.md).

## What it plays

The card chooses the chips for each tune from the file's header.

| System | Sound chips | Tested with | Load (core 1 / core 0) |
|---|---|---|---|
| Sega X board | YM2151 + SegaPCM | After Burner, After Burner II, Out Run | 30-60% / 35-63% |
| Arcade, YM2151 only | YM2151 | Street Fighter II (Gottlieb) | 60% / 60% |
| Sega Mega Drive / Genesis | YM2612 (with its DAC drums) + SN76489 | Sonic 1 and 2, Lemmings | 37-47% / 37-48% |
| Sega Hang-On board | YM2203 + SegaPCM | Space Harrier, speech included | 25% / 44% |
| SNK Neo Geo | YM2610 (FM, SSG, ADPCM-A, ADPCM-B) | Metal Slug | 29% / 69% |
| Atari 8-bit (SAP files) | POKEY, or two POKEYs in stereo, run by the tune's own 6502 player | Yoomp! (stereo), Ghostbusters (sample voice included) | 17-74% / unused |

All of these were checked by ear on the real board.

**SAP files:** all five types work: B, C, D and S (a 6502 player, with POKEY timer interrupts, ANTIC's stolen cycles, WSYNC, the console speaker and COVOX samples), and R (a plain dump of the POKEY registers each frame). Over the whole of ASMA, every C, D and S tune plays, and all but 15 of the 3824 type B tunes do; those 15 have faulty players or headers, or are silent.

## Hardware

![The three parts: ESP32-S3 board, PCM5102A DAC board and microSD board](docs/parts.jpg)

- **ESP32-S3 DevKitC-1 N16R8 clone:** two cores at 240 MHz, 16 MB flash and 8 MB PSRAM. The PSRAM holds the unpacked tune and its sample ROMs.
- **PCM5102A I2S DAC board** (the common purple one): line out to an amplifier or sound bar, not to a bare speaker.
- **3.3 V microSD board** for SPI: a small one with no regulator or buffer, just the card socket and 10k pull-ups, powered from the ESP32's 3V3.

The wiring, the DAC's solder pads and the board's jumpers are in [boards/standalone/README.md](boards/standalone/README.md).

Each board has its own folder in [`boards/`](boards/), with its README and hardware files:

- [`boards/standalone/`](boards/standalone/README.md): the ESP32-S3 board with the DAC and SD boards, described here.
- [`boards/spectrum/`](boards/spectrum/README.md): the ZX Spectrum card (PCB, GALs, the Z80 programs in `z80/`).
- [`boards/touch28/`](boards/touch28/README.md): the Waveshare 2.8" touch screen player.

The firmware for all of them is in `src/` (each card's own part in `src/<card>/`).

## Using it

1. Copy `.vgm`, `.vgz` or `.sap` files to the root folder of a FAT32 SD card. Sub-folders are not searched. [vgmrips.net](https://vgmrips.net) has thousands of VGM tunes, and [ASMA](https://asma.atari.org) has the Atari ones. None are included here, because the music belongs to its composers and publishers.
2. Power the board. It lists each tune's chips and tags on the USB serial port (115200 baud), then plays the tunes in turn:
   - **VGM:** each tune's loop plays twice.
   - **SAP:** every song in the file plays in turn, each for its length from the file's header; a song that loops fades out over 5 s.
3. Use the **BOOT** button:
   - **Tap** it to step the output filter: off (LED green), 16 kHz (yellow, the default) and 10 kHz (orange).
   - **Hold** it for a second to skip to the next tune, or to the next song of a SAP file.

The LED is blue while the card starts, red if the SD card can't be read, and purple if there are no tunes. While music plays it is a disco light: the bass sets its brightness and changes its colour on each beat, and the high notes move the colour slowly.

The level is set automatically. Quiet tunes are boosted up to four times. Whenever a sample would go over about 60% of full scale, the gain drops at once and stays down for the rest of the tune. That leaves headroom for amplifiers and sound bars that distort near the PCM5102A's full 2 V output.

## How it works

```mermaid
flowchart LR
    SD[(SD card)] -->|tune unpacked into PSRAM| P0
    SD --> P1
    subgraph core1 [Core 1]
        P0[Part 1: first half of the FM channels]
    end
    subgraph core0 [Core 0]
        P1[Part 2: the other FM channels, plus SegaPCM, SN76489, SSG, ADPCM and DAC drums]
    end
    P0 --> M[Mix: the chip's own rounding or clamp, on the total]
    P1 --> M
    M --> F[Low-pass filter and automatic level] --> DAC[PCM5102A]
```

- **Emulation:** the FM chips are emulated by [ymfm](https://github.com/aaronsgiles/ymfm), Aaron Giles' FM library, which MAME also uses. SegaPCM and the SN76489 are this project's own code; the SegaPCM follows MAME's behaviour.
- **Two cores:** one emulated YM2151 needs about 117% of an ESP32-S3 core. So every tune is played by two engine "parts", one per core. Each part gets every register write but makes only half of the FM channels, and the second part also makes the other chips. The parts' raw outputs are added before the chip's own rounding is applied. That makes the two-core result identical, sample for sample, to one emulated chip.
- **Sample rates:** the DAC runs at the FM chip's own rate: 62,500 Hz for a 4 MHz YM2151, 53,267 Hz for the Mega Drive's YM2612, and 55,556 Hz for the YM2203 and YM2610. The other chips are brought to that rate. The SN76489 and the SSG are stepped at their own clock and averaged, which keeps high notes clean.
- **Neo Geo samples:** the ADPCM sample ROMs are read where they lie in the unpacked file, so a tune whose header claims 16 MB of ROM still fits.
- **Atari SAP:** `src/sap.cpp` runs the tune's 6502 player on this project's own 6502 emulator, with the Atari's memory map and timing. The POKEY (`src/pokey.h`, also this project's own) works from events: it jumps from one channel underflow to the next, and averages each output sample over 32 machine cycles. It plays at the POKEY's clock / 32 (55,420 Hz on a PAL machine), on core 1 only. Channels that can't be heard skip their events, which keeps sample players (thousands of underflows a second) in real time.

The engine (`src/engine.h`, `src/engine.cpp`) doesn't depend on the ESP32. `tools/pc/vgmrender.cpp` runs the same engine on a PC: it writes a WAV file and checks that the two-core split matches one chip. `tools/pc/saprender.cpp` does the same for SAP files, and `tools/pc/sap2r.cpp` turns any SAP tune into a type R file. See [tools/pc/README.md](tools/pc/README.md).

## Building

[PlatformIO](https://platformio.org) with ESP-IDF 5.2.1. There are three firmwares for the same board, and one for the touch screen board ([boards/touch28/README.md](boards/touch28/README.md)):

- `esp32s3` (the default): the standalone player described above ([`boards/standalone/`](boards/standalone/README.md)).
- `spectrum`: the card driven by a ZX Spectrum ([`boards/spectrum/`](boards/spectrum/README.md)). It answers the menu's commands ([`boards/spectrum/z80/PROTOCOL.md`](boards/spectrum/z80/PROTOCOL.md)), plays the tunes with the same player, and loads the menu into the Spectrum at power-on and reset. The menu is built in; a `spectrum.bin` in the SD card's top folder is loaded instead, if there is one. Not tried on hardware yet.
- `spectrum_test`: the card's stage 1 mailbox test for the breadboard ([`boards/spectrum/breadboard.md`](boards/spectrum/breadboard.md)).
- `touch28`: the touch screen player on the Waveshare ESP32-S3-Touch-LCD-2.8 ([`boards/touch28/`](boards/touch28/README.md)).

The Spectrum card's sources, pins and build list are in `src/spectrum/`, and its Spectrum side (the menu, the test program) in [`boards/spectrum/z80/`](boards/spectrum/z80/).

```
pio run
pio run -t upload --upload-port COM12
pio run -e spectrum -t upload --upload-port COM12
pio run -e spectrum_test -t upload --upload-port COM12
```

`platformio.ini` sets `VGM_CARD` for each card's env, and `src/CMakeLists.txt` then takes that card's sources from `src/<card>/card.cmake`. Cards for other computers can be added the same way, each in its own folder.

The Spectrum card can also be tried without any hardware: `tools/pc/cardemu.py` runs it on the PC, with ZEsarUX as the Spectrum, the card's menu ([`boards/spectrum/z80/menu.asm`](boards/spectrum/z80/menu.asm), commands in [`boards/spectrum/z80/PROTOCOL.md`](boards/spectrum/z80/PROTOCOL.md)) and the tunes through the PC's speakers. See [tools/pc/README.md](tools/pc/README.md).

Use your board's port in place of COM12: it's the USB-C socket for serial, which has a CH343 chip behind it.

Some of these boards have an XMC flash chip (ID 20 70 18) that the IDF 5.2.1 bootloader doesn't recognise, so the board reboots for ever with "XMC flash startup fail". `tools/xmc_flash_fix.py` builds a patched copy of the bootloader's flash code for this project only, without changing the installed framework.

## Status and plans

- [x] YM2151, SegaPCM, YM2612 + SN76489, YM2203, YM2610
- [x] Chips chosen per tune, and split over both cores
- [x] Atari SAP files: POKEY (mono or stereo) and a 6502, all SAP types
- [x] A touch screen player with a file browser ([`boards/touch28/`](boards/touch28/README.md))
- [ ] A ZX Spectrum as the controller, through its expansion bus: two GALs, a 74HCT573 and a 74HCT595 as a mailbox, 74HC4050s down to 3.3 V (design and schematic in [`boards/spectrum/`](boards/spectrum/README.md))
- [ ] A carrier PCB for the ESP32-S3, the DAC and the SD board

## Credits and licence

- [ymfm](https://github.com/aaronsgiles/ymfm) by Aaron Giles, BSD 3-Clause licence (`components/ymfm/LICENSE`)
- SegaPCM behaviour from [MAME](https://github.com/mamedev/mame)'s `segapcm.cpp`
- The VGM format and tunes: [vgmrips.net](https://vgmrips.net)
- The SAP format: [ASAP](https://asap.sourceforge.net/sap-format.html); Atari tunes: [ASMA](https://asma.atari.org)

This project's own code is under the MIT licence: see [LICENSE](LICENSE).
