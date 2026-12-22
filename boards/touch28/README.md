# Touch screen player

The VGM and SAP player on a **Waveshare ESP32-S3-Touch-LCD-2.8**: a small all-in-one board with a
2.8" touch screen, a DAC with an amplifier, speaker connectors and a TF card slot. It is the same
player as the standalone card. It plays the same tunes (arcade and console VGM, Atari SAP), using the same
emulation and the same two-core split. It adds a file browser and player controls on the screen, so it
needs no PC or Spectrum to drive it.

Status: built and working. Everything below was checked on the real board.

## The board

- **ESP32-S3R8:** two cores at 240 MHz, 8 MB PSRAM (holds the unpacked tune), 16 MB flash.
- **Screen:** ST7789T3, 240 x 320, on SPI. Used in portrait, with the USB socket at the bottom.
- **Touch:** CST328 on I2C.
- **Sound:** PCM5101 DAC, then an amplifier with a volume knob on the board and a connector
  for two small speakers. This gives stereo.
- **TF card:** in SD mode, 1 bit wide.
- **USB-C:** goes straight to the ESP32-S3's own USB, for flashing and the serial console.
  No driver needed.
- Also on the board, not used here: an IMU, a real-time clock and a battery charger.

### Pins

| Part | Signal | GPIO | | Part | Signal | GPIO |
|---|---|---|---|---|---|---|
| DAC | BCK | 48 | | Touch | SDA | 1 |
| | LCK | 38 | | | SCL | 3 |
| | DIN | 47 | | | INT | 4 |
| Screen | MOSI | 45 | | | RST | 2 |
| | SCLK | 40 | | TF card | CLK | 14 |
| | CS | 42 | | | CMD | 17 |
| | DC | 41 | | | D0 | 16 |
| | RST | 39 | | | D3 | 21 |
| | Backlight | 5 | | Power | Hold | 7 |

All of these are wired on the board itself: there is nothing to connect except the speakers. They
are taken from Waveshare's demo code and schematic, and are listed in
[`src/touch28/pins.h`](../../src/touch28/pins.h).

## Using it

1. Copy `.vgm`, `.vgz` or `.sap` files to a FAT32 TF card. Folders are fine: the browser
   shows them all, so you can sort tunes by system or game.
2. Turn the volume knob down, then power the board from USB.
3. Pick a tune and use the player screen, described below.

The board remembers the volume, the filter and the folder you were in, even after a power-off. It saves
them a few seconds after the last change.

### The file browser

- The browser lists the folders first, then the tunes, each in A to Z order.
- Tap a folder to open it, or **..** to go back up one.
- A long folder is shown 80 entries at a time, with **More** and **Previous** rows.
- Tap a tune to play it. The tunes in its folder become the playlist: when one ends, the next
  one plays. After the last one, the player stops.
- **Now** (top right) goes back to the player screen while a tune is playing.

### The player screen

- **Top bar:**
  - **Files** goes back to the browser.
  - The tune's place in the playlist (for example 3 / 12).
  - The **filter** button steps the output low-pass filter: Off, 16k (the default) and 10k.
- **Tags:** the title (it scrolls if it is too long), the game, the system and date, the
  composer, and the sound chips used. These come from the VGM file's GD3 tags or the SAP file's
  header.
- **Disco light:** the orb in the middle follows the music. The bass sets its brightness and
  changes its colour on each beat, and the high notes move the colour slowly. The ring around it
  shows the level.
- **Progress bar:** shows the time played and the tune's length. A SAP file with several songs also
  shows which song is playing (for example 2/6).
- **Buttons:**
  - **Stop.**
  - **Previous:** goes back to the start of the tune, or to the previous tune if this one has
    played for less than 3 seconds.
  - **Play / pause.** After a stop, it plays the same tune again from the start.
  - **Next:** goes to the next tune, or to the next song of a SAP file with several songs.
- **Volume slider:** along the bottom. It works on top of the volume knob on the board. Its scale
  is squared, so equal steps on the slider sound about equally loud.

## Building and flashing

[PlatformIO](https://platformio.org) with ESP-IDF 5.2.1, the same as the other firmwares, as the
`touch28` env:

```
pio run -e touch28
pio run -e touch28 -t upload --upload-port COM6
```

Use your own board's port in place of COM6. The board appears as a USB serial / JTAG device
(VID 303A).

The serial console is on the same USB port.

- **Boot log:** the board starts before a terminal can open the port, so you miss it. To see the
  boot log, reset the board by RTS from the terminal.
- **What it prints:** each tune's chips, its tags and the load on each core, as the standalone player does.

The screen uses [LVGL](https://lvgl.io) 8.3.11. The ESP-IDF component manager downloads it into
`managed_components/` (not in git), and `dependencies.lock` pins the version. Only the `touch28`
build includes it:

- The top `CMakeLists.txt` adds `boards/touch28/lvgl_dep` (in this folder) as a component.
- It also adds `sdkconfig.touch28.defaults` (LVGL settings, fonts, USB console).

The other firmwares are left as they were.

## How it works

```mermaid
flowchart LR
    SD[(TF card)] --> UI
    subgraph core0 [Core 0]
        UI[Screen and touch: LVGL, browser, player screen]
        P1[Engine part 2: other FM channels and the other chips]
    end
    subgraph core1 [Core 1]
        PT[Player task: loads the tune]
        P0[Engine part 1: first half of the FM channels]
    end
    UI -->|playlist, buttons, volume, filter| PT
    PT --> P0
    PT --> P1
    P0 --> M[Mix, filter, level, volume] --> DAC[PCM5101 and amplifier]
    P1 --> M
    M -->|tags, time, level, disco colour| UI
```

- **Shared player:** the board uses the same player and engine as the standalone card
  (`src/vgmplay.cpp`, `src/engine.cpp`, `src/sap.cpp`). The player has hooks that let the screen control it:
  - pause, skip, volume and the filter;
  - the song number, the length and the level.

  Their defaults leave the other firmwares unchanged.
- **UI task:** the screen and touch run on core 0, at a lower priority than the engine's helper task there, so
  the music always comes first. The screen is redrawn 25 times a second.
- **Disco light:** the standalone player shows it on the board's RGB LED. Here that LED's pin is the DAC's
  BCK, so the LED colour is drawn as the orb on the screen.
- **Loads with the screen running** (core 1 / core 0, no clipping):

  | Tune | Load |
  |---|---|
  | Metal Slug Stage 1 (YM2610) | 30% / 72% |
  | Final Take Off (YM2151 + SegaPCM) | 54% / 65% |
  | Green Hill Zone (YM2612 + SN76489) | 44% / 52% |
  | SAP tunes | up to about 80% on core 1 |

### Things that took some finding

- **Touch drop-outs:** the CST328 sometimes reports no touch for a moment while the finger is still down.
  That turned one tap into two, so play / pause bounced back. A touch now ends only after three
  empty reads in a row (60 ms).
- **TF card in SPI mode:** a card that an earlier program used in SPI mode stays in that mode until its
  power goes off. Flashing or a reset doesn't clear it, and the card then only answers in SPI mode.
  So if SD mode fails, the card is mounted in SPI mode on the same pins.
- **Screen setup:** portrait with the USB at the bottom needs the X axis mirrored, BGR colour order and
  inverted colours. Waveshare's own ST7789T3 setup commands (in
  [`src/touch28/display.c`](../../src/touch28/display.c)) set little-endian pixels, so LVGL needs no
  byte swap.

## Files

- [`src/touch28/`](../../src/touch28/): the firmware.
  - `main.c`: the player task, playlist, tags and TF card.
  - `ui.c`: the browser and player screen.
  - `display.c`: the screen, backlight and touch.
  - `settings.c`: the remembered settings.
  - `led.c`: the disco light colour.
  - `pins.h`, `card.cmake`: the pins and the build list.
- `boards/touch28/lvgl_dep/` (in this folder): pulls in LVGL for this build only.
- [`sdkconfig.touch28.defaults`](../../sdkconfig.touch28.defaults): its ESP-IDF settings.
