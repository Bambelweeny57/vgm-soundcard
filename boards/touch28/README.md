# Touch screen player

The VGM and SAP player on a **Waveshare ESP32-S3-Touch-LCD-2.8**: a small all-in-one board with a
2.8" touch screen, a DAC with an amplifier, speaker connectors and a TF card slot. It is the same
player as the standalone card. It plays the same tunes (arcade and console VGM, Atari SAP), using the same
emulation and the same two-core split. It adds a file browser and player controls on the screen, so it
needs no PC or Spectrum to drive it.

Status: built and working. Everything below was checked on the real board.

| The file browser | The player screen |
|---|---|
| ![The file browser in the Last Resort folder](screenshots/browser-3d.png) | ![The player screen playing Last Resort's title](screenshots/player-3d.png) |

These are screenshots taken from the board itself (see "Screenshots" below), at the screen's real size.

## The board

- **ESP32-S3R8:** two cores at 240 MHz, 8 MB PSRAM (holds the unpacked tune), 16 MB flash.
- **Screen:** ST7789T3, 240 x 320, on SPI. Used in portrait, with the USB socket at the bottom.
- **Touch:** CST328 on I2C.
- **Sound:** PCM5101 DAC, then an amplifier with a volume knob on the board and a connector
  for two small speakers. This gives stereo.
- **TF card:** in SD mode, 1 bit wide.
- **USB-C:** goes straight to the ESP32-S3's own USB, for flashing and the serial console.
  No driver needed.
- **Battery:** a connector for a LiPo cell, with a charger that runs from USB. The PWR button
  switches the board on and off when it runs from the battery.
- Also on the board, not used here: an IMU and a real-time clock.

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
| | | | | | PWR button | 6 |
| | | | | | Battery (ADC) | 8 |

All of these are wired on the board itself: there is nothing to connect except the speakers. They
are taken from Waveshare's demo code and schematic, and are listed in
[`src/touch28/pins.h`](../../src/touch28/pins.h).

## Using it

1. Copy `.vgm`, `.vgz` or `.sap` files to a FAT32 TF card. Folders are fine: the browser
   shows them all, so you can sort tunes by system or game.
2. Turn the volume knob down, then power the board from USB, or hold PWR for about 2 seconds
   when it runs from a LiPo (the board has to start up before it can keep itself on).
3. Pick a tune and use the player screen, described below.

The board remembers the volume, the filter and the folder you were in, even after a power-off. It saves
them a few seconds after the last change.

### Power and the battery

- **Switching on** from the LiPo: hold PWR for about 2 seconds. A quick tap lets go before the
  board has started up and latched its own power, and it goes straight off again.
- **Switching off:** tap ⏻ at the right of the browser's top bar (only there, so it isn't tapped by accident).
  That opens the power panel: the battery's level and voltage, **Switch off** and **Cancel**.
  Holding PWR for 2 seconds does the same without asking. The music stops, the settings are saved and the
  board switches off. On USB power it can't switch itself off: it goes dark and silent until PWR
  is pressed again, then starts up afresh.
- **The battery icon** at the right of both top bars:
  - **On the battery:** a battery filled to its level, with its percentage. The fill is green,
    amber at 30% and below, and red at 12% and below.
  - **Charging:** the same, with a lightning bolt through it.
  - **On USB with no LiPo, or a full one:** a green USB plug.

  The percentage comes from the battery's voltage on a typical LiPo curve, so it is good to about
  10%. Nothing on the board tells the ESP32 directly that USB is plugged in or that the battery is
  charging, so it works these out:
  - **USB:** a PC on the USB port, a battery voltage that keeps rising (a plain USB charger), or
    the battery at 4.17 V or more, as only the charger holds it that high. A plain USB charger
    also shows at once by the jump it gives the voltage (60 mV in 4 seconds). Once seen, it counts as
    USB until the voltage drops fast (60 mV in 4 seconds), as it does when the plug comes out, or
    the PC stops talking to it.
  - **Charging:** on USB with a LiPo fitted. Near the end of a charge the charger holds the cell
    at 4.2 V while the current tapers (the red LED stays on), so the voltage can't tell when it
    is done. When it is, the board runs from the cell and its voltage starts to fall while still
    on USB: then the bolt goes. While charging, the charger lifts the voltage (about 140 mV at
    full current, less near the end), so the percentage takes that off to show the resting charge.
    The lift comes and goes the moment the plug does, so on plugging in or out the percentage is
    held until the voltage is steady again (10 seconds to 2 minutes): after unplugging, the cell
    first sags under the board's load and then creeps back up.
  - **Full:** on USB at 4.17 V or more counts as full: 100% and no bolt. A full cell resting on
    USB reads about 4.18 V, just like one still being topped up at the end of a charge, so the
    bolt goes a little before the red LED does. A full cell off USB rests at 4.15-4.18 V, which
    is 100% too.
  - **One way:** the percentage only goes down on the battery and only up while charging, so it
    doesn't tick back and forth by a point (1% is only 8-10 mV). It may jump either way only after
    start-up, plugging in or out, or the bolt coming or going.
  - **No LiPo:** the charger then holds the battery pin at 4.2 V, just like a full LiPo, and
    the screen shows the USB plug. A LiPo shows itself by reading below 4.10 V at some point,
    which the bare pin never does; that is remembered, so after a restart on USB with a nearly
    full LiPo it still shows the battery.

### The file browser

- The browser lists the folders (yellow icons) first, then the tunes (light blue notes), each in A
  to Z order.
- The top bar shows the folder's name. At the top of the card it shows the card's own name (the
  volume label you gave it), with a light purple SD card icon.
- Tap a folder to open it, or **..** to go back up one.
- A long folder is shown 80 entries at a time, with **More** and **Previous** rows.
- Tap a tune to play it. The tunes in its folder become the playlist: when one ends, the next
  one plays. After the last one, the player stops.
- **⏻** (top right) opens the power panel (see "Power and the battery").
- The **♪** button (next to ⏻) goes back to the player screen while a tune is playing.

The look follows TouchDuino's "glass" style: gradient bars and buttons with thin bright rims, and
round control buttons like pan-head screws in bevelled holes, which sink when pressed. Only
opaque gradients are used (no shadows or large see-through areas), so it stays quick to draw.

### The player screen

- **Top bar:**
  - **Files** goes back to the browser.
  - The tune's place in the playlist (for example 3 / 12).
  - The battery or USB icon.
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
  - **Next:** goes to the next tune, or to the next song of a SAP file with several songs. On the
    last tune it goes back to the first.
- **Volume slider:** along the bottom. It works on top of the volume knob on the board. Its scale
  is squared, so equal steps on the slider sound about equally loud.

## The case

<img src="case-render.png" alt="A render of the player in its orange PLA case" width="400">

*A render of the printed case in orange PLA, made from the STLs below with the player screen on the
display. On the right side: the BOOT and RESET holes, the printed PWR button and the TF card slot.*

The board, its two speakers and a LiPo fit in a 3D-printed case:
[Waveshare ESP32S3 2.8inch Display Case](https://www.printables.com/model/1253887-waveshare-esp32s3-28inch-display-case)
by JazzzzX on Printables, released into the public domain. It has openings for the speaker grille,
the TF card and the buttons. The files are in [`case/`](case/):

- `touch28-case-top.stl` and `touch28-case-lid.stl`: the parts to print, changed from the
  published ones by [`modify_case.py`](case/modify_case.py) (FreeCAD 1.0, `freecadcmd modify_case.py`):
  - The USB-C opening is 4 mm wider and 2 mm taller: 14.5 x 6.5 mm instead of 10.5 x 4.5 mm,
    so a plug's moulding fits.
  - The shell is 10 mm deeper (30 mm instead of 20 mm), to make room for the LiPo and the speakers.
    The extra depth goes in behind the button and USB openings, so they stay where they were.
  - The lid's screw holes are moved to the board's mounting holes and widened to 3.2 mm. The published
    holes are 38.8 x 58.3 mm apart, but the board's are 41.0 x 60.0 mm apart and 2.5 mm across
    (Waveshare's 2D drawing on [their wiki](https://www.waveshare.com/wiki/ESP32-S3-Touch-LCD-2.8)).
  - The PWR button's hole (the one next to the TF card slot) is widened from 2.3 to 3.6 mm, with a
    6 mm recess 1 mm deep in the wall's inside face. The board's tiny switch sits about at that face.
- `touch28-pwr-button.stl`: a top-hat button for that hole, made by the same script. Print it
  standing on its brim. Fit it from the inside before the board goes in: the 5.4 mm brim sits in the
  recess and the 3.2 mm stem stands 1 mm out of the wall. The brim is 0.2 mm thinner than the recess,
  so it doesn't hold the switch down.
- `waveshare-case-top.stl` and `waveshare-case-bottom.stl`: the two parts as published.

Printed in PETG on an Anycubic Kobra S1 with a 0.4 mm nozzle. Slicer projects (`.3mf`) aren't kept in
the repo: load the STLs into your own slicer.

**Fixings:** the design comes with printed M2.5 screws. Brass stand-offs and machine screws are much
better on an FDM printer: 4x M2.5 brass stand-offs, **18 mm body + 6 mm thread**, and 4x M2.5 x 6 mm
machine screws. So the printed screw isn't included here. 6 mm stand-offs were too short even in the
published shell.

**Fitting it:** push the PWR button in from the inside first, then the board. The LiPo sits behind
the board; pad it (a bit of foam) so it doesn't rattle.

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

### Screenshots

The firmware keeps a copy of the screen. Send it an `s` on the console and it sends the copy back,
as base64 text, while it keeps playing. [`screenshot.py`](screenshot.py) does that and saves a PNG:

```
python boards/touch28/screenshot.py COM6 player.png
python boards/touch28/screenshot.py COM6 player-big.png --scale 2
```

The console has no driver, so it drops what the PC hasn't taken in time. The board therefore sends
the picture slowly, and a screenshot takes about 9 seconds. It runs with PlatformIO's Python, which
has pyserial. Close any serial monitor on the port first.

The screen uses [LVGL](https://lvgl.io) 8.3.11. The ESP-IDF component manager downloads it into
`managed_components/` (not in git), and `dependencies.lock` pins the version. Only the `touch28`
build includes it:

- The top `CMakeLists.txt` adds `boards/touch28/lvgl_dep` (in this folder) as a component.
- It also adds `sdkconfig.touch28.defaults` (LVGL settings, fonts, USB console).

The other firmwares are left as they were.

## How it works

```mermaid
flowchart LR
    TP[CST328 touch] -->|I2C, every 20 ms| UI
    subgraph core0 [Core 0]
        UI[UI task: LVGL, browser and player screen]
    end
    subgraph core1 [Core 1]
        PT[Player task: playlist, tags, loading]
    end
    UI -->|SPI 80 MHz, DMA in 40-line bands| LCD[ST7789T3 screen]
    UI <-->|volume, filter, folder| NVS[(NVS flash)]
    TF[(TF card, SD mode)] -->|folder lists| UI
    UI -->|playlist, buttons| PT
    TF -->|tune, unpacked into PSRAM| PT
    PT --> ENG[Shared player and engine, on both cores]
    ENG -->|I2S| DAC[PCM5101] --> AMP[Amplifier and volume knob] --> SPK[Speakers]
    ENG -->|tags, time, level, disco colour| UI
```

- **The UI task** ([`ui.c`](../../src/touch28/ui.c), core 0, priority 3):
  - runs LVGL, the browser and the player screen;
  - updates the player screen 25 times a second from what the player publishes: the time, the level and the disco colour;
  - saves the settings 3 s after a change.

  Its priority is below the engine's helper task on core 0, so the music always comes first.
- **The player task** ([`main.c`](../../src/touch28/main.c), core 1):
  - takes the playlist and the button presses from the UI;
  - reads and unpacks each tune into PSRAM, and parses its GD3 tags or SAP header for the screen;
  - starts the shared player;
  - moves on to the next tune when one ends.
- **The shared player** (`src/vgmplay.cpp`, `src/engine.cpp`, `src/sap.cpp`) is the same as on the
  standalone card. A VGM tune's FM channels are split over both cores; SAP tunes run on core 1.
  Generic hooks let the screen drive it:
  - pause, skip, volume and the filter;
  - the song number, the length and the level.

  The hooks' defaults leave the other firmwares unchanged.
- **The screen** ([`display.c`](../../src/touch28/display.c)):
  - LVGL draws into two 40-line bands in internal RAM and sends one by DMA while it draws the other.
  - A copy of the whole screen in PSRAM is kept for screenshots.
  - The backlight is PWM, and stays dark until the first picture is drawn.
- **The disco light:** the standalone player shows it on its RGB LED. Here that LED's pin is the
  DAC's BCK, so [`led.c`](../../src/touch28/led.c) keeps the colour and the screen draws it as the orb.
- **Volume:** two controls in a row. The slider scales the samples before the DAC, and the knob
  sets the amplifier's gain.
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
- **The card's name:** ESP-IDF builds FatFs without its label function, so the firmware reads the
  name from the card itself: the volume entry in the root folder (where Windows keeps it), or
  else the boot sector's copy.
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
  - `power.c`: the battery level, USB and charging, and the PWR button.
  - `led.c`: the disco light colour.
  - `pins.h`, `card.cmake`: the pins and the build list.
- In this folder:
  - `lvgl_dep/`: pulls in LVGL for this build only.
  - `screenshot.py`: takes a screenshot from the board.
  - `screenshots/`: the pictures above.
  - `case/`: the 3D-printed case (see "The case").
- [`sdkconfig.touch28.defaults`](../../sdkconfig.touch28.defaults): its ESP-IDF settings.
