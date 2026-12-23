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

## Wiring (built and playing)
| DAC | ESP32-S3 | | SD | ESP32-S3 |
|---|---|---|---|---|
| VIN | 3V3 (or 5V with IN-OUT bridged) | | VCC | 3V3 (3.3 V board since 2026-12-20; the old 5V board needed 5Vin with IN-OUT bridged) |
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
- DAC power (2026-12-18): VIN goes to the board's own 3.3V regulators, so 3.3V or 5V both work.
  Start on the ESP32's 3V3 pin (no ESP32 change needed). A3V3 on the long header is the DAC's
  regulated 3.3V output: never feed power into it.
- ESP32 header P1 starts 3V3, 3V3, RST, 4, 5, 6 at the antenna end, so the DAC wires are all there
  apart from GND.
- DAC top-edge holes, front view left to right: FLT, DEMP, XSMT, FMT, A3V3, AGND, ROUT, AGND, LOUT.
- ESP32 board jumpers (user's own board, ESP32-S3-4 to 7.jpg; meanings from the YD-ESP32-S3 guide in
  `docs/`, a very similar board): "IN-OUT" on the front, next to pins 11/12, is open = 5Vin is an
  input only. Bridge it to get 5V out for the DAC and SD board, then don't feed 5V in. Measure 5Vin on
  USB before and after. "USB-OTG" on the back is open: leave it.
- RGB LED (GPIO 48): the guide says to bridge "RGB" pads; the user's board seems to have a 0 ohm link
  fitted there instead, so it should just work. A blink test (`docs/Example LED.txt`) is a good first flash.
- All the signals used (4, 5, 6, 10-13) are on the same side of the board as 3V3 and 5V. That
  row ends 13, 14, 5Vin, GND at the USB end.
- COM USB socket (the one on the TX/RX side) for flashing and serial. CH343P chip, may need the WCH
  driver. ESP32-S3-N16-R8-015.jpg labels the two sockets the other way round: go by the print on the board.
  If it isn't detected: hold BOOT, tap RST, release BOOT.

## Build and first flash (2026-12-16)
- PlatformIO, ESP-IDF 5.2.1 (espressif32@6.6.0, same as TouchDuino): `pio run`, then
  `pio run -t upload --upload-port COM12` (CH343; the port number can change). Tell the user first.
  Run pio from PowerShell.
- `src/main.c` is a board test: blinks the RGB LED and prints cores, flash and PSRAM.
- The flash chip is an XMC with ID 20 70 18, which IDF 5.2.1's bootloader doesn't know: it rebooted
  for ever with "XMC flash startup fail". `tools/xmc_flash_fix.py` builds a patched copy of
  bootloader_flash.c for this project only. Check if it is still needed when updating the platform.

## Plan
Videos of the board playing are in `videos/` (git-ignored: copyrighted music, phone metadata).

- [x] Test tone through the DAC, heard on the user's sound bar 2026-12-18 (DAC on 3V3, pads set)
- [x] Read a VGM file from SD 2026-12-18: SPI at 20 MHz, long file names on, .vgz unpacked in PSRAM
      with the ROM's miniz (After Burner 495 KB in 262 ms). Card: 4 GB FAT32 labelled VGM.
      IN-OUT bridged, so 5Vin is now 5V out (SD board VCC).
- [x] YM2151-only tune; measure the CPU load 2026-12-18: Street Fighter II (Ken) plays cleanly in
      real time, confirmed by ear. ymfm (`components/ymfm`, BSD) needs ~117% of one core even from
      IRAM at -O3, so `src/vgmplay.cpp` runs two copies, one per core (channels 0-3 on core 1, 4-7 on
      core 0, both fed every write; halves summed, YM3012 rounding on the total): ~67% per core.
      DAC at the YM2151's own rate (clock / 64 = 62500 Hz), no resampling.
      Output: 16 kHz 2-pole low-pass by default (user's pick on After Burner: "more bassy"); BOOT
      button: tap steps off (LED green) / 16 kHz (yellow) / 10 kHz (orange); hold ~1 s skips to
      the next tune (2026-12-18). DAC auto-clears (silence) between tunes. Level: automatic, up to x4, dropping at once
      if a sample would pass 20000 (Ken stays x4; After Burner, raw peak ~17000, drops to ~1.1).
      Fixed x4 made After Burner clip ("bad wind"); x2 still distorted on the user's sound bar
      though only a few samples clipped: full scale (2 V) seems too hot for its input.
      The user first heard it as hissy/metallic, later as clean with identical output: probably
      the sound bar, not the code.
      `tools/pc/vgmrender.cpp` (PC, built with Zig) proved the two-core split bit-exact against one
      chip.
      SD mount is retried 3 times: after flashing, the first attempt often fails (0x102).
- [x] Add SegaPCM: After Burner 2026-12-18, confirmed by ear ("spot on"). `src/segapcm.h` (ours,
      modelled on MAME's segapcm.cpp) is shared by the firmware and the PC renderer. It runs on core 0
      with the second YM2151 half at clock / 128 = 31250 Hz, exactly half the YM2151 rate, and is
      interpolated up. Sample ROM (After Burner: 512 KB) in PSRAM. Mixed at 1.3x the YM2151 (1.0
      was a tiny bit quiet; VGMPlay uses 1.5). Load: core 1 ~58%, core 0 ~37%.
      Final Take Off (After Burner II, same board) also plays well; core 0 ~62% (more PCM channels).
      Also After Burner and Final Take Off (Melody Version), from 3D After Burner II (3DS, 2013) but
      for the same Sega X chips: play well ("goose bumps"). Final Take Off (Melody) has no loop point.
- [x] Chips chosen per tune from the VGM header (2026-12-19): `src/engine.h/.cpp` is shared by
      the firmware and the PC renderer. Two parts, one per core, each with its own FM chip copy
      making half the channels; the last part also makes the other chips. `mix()` adds the raw
      sums and applies the chip's own rounding / scaling to the total, so the split stays
      bit-exact. Only the SD card's root folder is played, in folder order: the user copies over
      what to test (2026-12-19). Subfolders of `vgm/` group the tunes by system.
- [x] Mega Drive (YM2612 + SN76489, Sonic), confirmed by ear 2026-12-19 ("perfect"; Sonic 1, Sonic 2, Lemmings): YM2612 split 3 + 3 channels (the DAC goes with
      channel 6) at clock / 144 = 53267 Hz; `src/sn76489.h` (ours) steps every clock / 16 and averages.
      YM2612 PCM from data blocks of type 0 (`0x8n`, `0xE0`); no tune uses the DAC stream commands
      (0x90-0x95). PC renderer: bit-exact, no clipping. Board: ~45% per core.
      SN76489 level (`PSG_SCALE` 0.5): ours swings +-4096 per channel, the real chip 0 to full, so half
      matches MAME's Mega Drive mix. At 1.0 Sonic sounded empty, drums faint (user, 2026-12-19): the
      PSG was as loud as all the FM together. The DAC drums do play (full level, peak 5440).
- [x] Space Harrier (Hang-On board: YM2203 + SegaPCM at 8 MHz), confirmed by ear 2026-12-19 ("fab").
      ymfm's YM2203 rates (up to clock / 4) are too fast, so `opn_part` clocks its FM at clock / 72 =
      55556 Hz (prescaler 6: every Space Harrier tune sets it with 0x2D) and steps the SSG at
      clock / 16, averaged per sample, DC removed (the SSG only outputs positive levels), mixed at a full
      FM channel's level as MAME does. FM split 2 + 1 channels. SegaPCM (62500 Hz) resampled to 55556,
      at the same 1.3 as on the X board. Load: core 1 ~25%, core 0 ~44%. Wiwi Jumbo's FM is near full
      scale all through (in the tune; the automatic level copes).
- [x] Neo Geo (YM2610), Metal Slug confirmed by ear 2026-12-19 ("fab"). `opnb_part` clocks the FM
      and ADPCM at clock / 144 = 55556 Hz as ymfm's lower fidelity does (FM 2 + 2 channels; ADPCM-A,
      ADPCM-B and the SSG at clock / 32 with the second part; the clamp on the total in `mix()`). The
      ADPCM ROMs (data blocks 0x82 / 0x83) are read where they lie in the unpacked tune via a table
      of pieces (`rom_map`), not copied: the header's ROM size can be 16 MB. SSG at 0.19 (ymfm's 2/3,
      MAME's Neo Geo 0.28 vs 0.98 FM). Load: core 1 ~29%, core 0 ~69%. Metal Slug Stage 1 (2.4 MB)
      takes 3 s to unpack. Most of Metal Slug's music is ADPCM samples.
- [x] Atari POKEY / SAP files (user's idea 2026-12-21, not VGM): Yoomp! (stereo, type B) confirmed by
      ear on the board ("spot on"). `src/sap.cpp` runs the file's own 6502 player (our 6502,
      Atari memory map, chips at 0xD000-0xD7FF: RANDOM, VCOUNT, PAL, WSYNC) and feeds `src/pokey.h`
      (ours, event driven: jumps between channel underflows and averages each sample over 32
      machine cycles; output clock / 32 = 55420 Hz PAL). Stereo: POKEY at 0xD200 left, 0xD210 right.
      Types B, C, D and S (2026-12-21, from the SAP spec, asap.sourceforge.net/sap-format.html):
      D = INIT is the main program (I flag clear), PLAYER (optional) interrupts it every FASTPLAY
      lines with all registers saved, the first call before INIT's first instruction; S = no
      PLAYER, every FASTPLAY lines (default 78) 0x45 counts down and 0xB07B up when it hits 0.
      POKEY timer IRQs via 0xFFFE, BRK, the stable undocumented 6502 opcodes (LAX SAX SLO RLA SRE
      RRA DCP ISC ANC ALR ARR AXS LXA, SBC EB), ANTIC refresh (9 of 114 cycles a line), WSYNC to
      cycle 104, the console speaker (CONSOL bit 3) and COVOX (tag COVOX D600). RETURN_PC is
      0xD210: ripped players do INC $0101,X on the pushed return address and end with RTI, so its
      low byte must not be 0xFF. Checks: `tools/pc/sap_tests.py` (hand-made tunes, pitch exact)
      and `tools/pc/sapcheck.cpp` over all of ASMA (2025-12-20, downloaded to
      D:/Github/Tools/_dl/asma, not in git): every C, D (751) and S (7) tune plays; 15 of 3824 B
      don't (Ezcan Kemal's and 2 others' PLAYER never returns, Questron runs into BRK at 0, 6
      silent, Arex's header lacks INIT/PLAYER). Type R (2026-12-21): a raw dump of 0xD200-0xD208 every FASTPLAY lines,
      no 6502; the spec (which says no player supports it) gives no stereo layout, so ours is 18
      bytes a frame, left then right; the data may follow the header with or without 0xFF 0xFF. ASMA
      has no R tunes: `tools/pc/sap2r.cpp` makes them from any SAP via a POKEY write hook (register
      state at each frame's end). Examples Yoomp_R.sap (song 3, stereo) and International_Karate_R.sap
      in vgm/Pokey (spectra 0.86-0.89 alike vs the originals; the phase differs, writes land at the
      frame start). Pitch tests R1-R3 in sap_tests.py.
      The standalone plays every song of a .sap in turn, each
      for its TIME, then a 5 s fade if it loops; hold BOOT = next song. Core 1 ~17% (Yoomp) to ~70% (Ghostbusters, D, NTSC; was 98% before the hot code went to IRAM, timers were checked only when due and idle D/S jumps to the next IRQ), core 0 unused. D and S tunes confirmed by ear 2026-12-21 ("sounds great"; Ghostbusters "perfect", sample voice included).
      Channels that can't be heard and have no IRQ (silent, or volume-only as sample players use)
      make no events: `pokey::skip` catches them up in one go at the next register write (output
      bit-exact over all of ASMA, checked by hashing). Digital_Trash (D; channel 3 at 1.79 MHz,
      period 4, volume-only) was 126% of core 1 on the board (too slow): its 443k underflows a second
      were the cost. Now 74% on the board, 108x real time on the PC (was 57x); all of ASMA a third faster.
      Volume-only channels still go through the high-pass filter (audible()), so they count as heard then.
      Disco light (user's wish 2026-12-21): `led_disco` (set only by main.c) makes the shared output
      drive the RGB LED from the music: bass = brightness and a hue jump of 1/3 at each beat, highs =
      hue drift; a filter tap shows the filter's colour for 1 s.
      vgmplay.cpp's output (filter, level, button, I2S) is now `output`, shared by vgm_play and
      sap_play. PC: tools/pc/saprender.cpp. The user's six "Yoomp (n).sap" were one file (6 songs).
- [x] Touch screen player (user's idea 2026-12-22): a Waveshare ESP32-S3-Touch-LCD-2.8 (ESP32-S3R8,
      16 MB flash, 8 MB octal PSRAM; ST7789T3 240x320 SPI, CST328 touch I2C 0x1A, PCM5101 + amplifier
      with a volume knob, 2 speakers, TF card on SDMMC 1-bit) on COM6 (the ESP32's own USB: console
      on USB Serial/JTAG; reset it by RTS to see the boot log). Env `touch28` (VGM_CARD=touch28,
      src/touch28/: pins.h from Waveshare's demo and schematic in D:/Github/Tools/_dl/waveshare28,
      not in git; display.c, ui.c, main.c, led.c). LVGL 8.3.11 via the component manager, for this
      build only (top CMakeLists.txt appends boards/touch28/lvgl_dep to EXTRA_COMPONENT_DIRS: `set` would
      drop PlatformIO's own entry, "Couldn't find the main target"; and adds sdkconfig.touch28.defaults).
      Portrait, USB at the bottom: MADCTL mirror X, BGR, inverted, 0xB0 0x00 0xE8 = little-endian
      pixels (no LV_COLOR_16_SWAP). GPIO 48 is the DAC's BCK here, so led.c keeps the shared
      player's LED colour (disco light, filter colour) for the screen. Browser (folders, .vgm .vgz
      .sap, 80 a page; a tapped tune's folder becomes the playlist) and player screen (GD3 / SAP tags,
      chips, disco orb with a level ring, progress, stop / prev / play-pause / next (SAP: next song),
      volume slider = vgm_volume squared, filter button). New shared hooks in vgmplay.cpp (board.h):
      vgm_pause, vgm_skip, vgm_volume, vgm_filter_req / vgm_filter, vgm_song / vgm_songs /
      vgm_length, vgm_level; defaults leave the other firmwares unchanged. The CST328 reports no
      touch for a moment while still pressed: a touch ends only after 3 empty reads (60 ms), else
      one tap was two (play/pause bounced). SD: if SD mode fails, SPI mode on the same pins (a
      card left in SPI mode by an earlier program only answers that until power-off). Confirmed
      2026-12-22 by the user: layout and taps "spot on", animations smooth; loads with the UI:
      Metal Slug core 1 30% / core 0 72%, Final Take Off 54 / 65%, Green Hill 44 / 52%, SAP as before.
      Remembered over power-off (2026-12-22, confirmed by the user): volume, filter and the browser's
      folder, in NVS (settings.c, namespace "player"), saved 3 s after the last change and only if
      different (a flash write stalls both cores for a moment).
      Screenshots (2026-12-22): display.c keeps a PSRAM copy of the screen; an 's' on the console
      sends it as base64 (boards/touch28/screenshot.py COM6 out.png, ~9 s). The console has no
      driver and drops what the PC hasn't taken: one tick's pause per 240-char line (FREERTOS_HZ is
      100); the script keeps only base64 lines (the player's messages come in between).
      The browser bar shows only the folder's name (a long path wrapped out of the bar).
      Power (2026-12-22, src/touch28/power.c, from Waveshare's schematic + demo): battery on GPIO 8
      (ADC1 ch 7, 200k/100k divider: x3, /0.9945), PWR key GPIO 6 (low = pressed), PWR_HOLD GPIO 7.
      Hold PWR 2 s = off (stop, save settings, backlight off, hold low; on USB it can't go off: dark
      until PWR is pressed, then restart). No USB or charge signal reaches the ESP32 (ETA6098 STAT
      only drives the red LED): USB = a PC's SOF (usb_serial_jtag_is_connected) or the voltage rising
      15 mV over 2 min; charging = USB and < 4.15 V. With no LiPo the pin reads 4.196-4.199 V on USB
      (measured), like a full LiPo on the charger: so USB and >= 4.17 V shows only a USB plug. The
      battery icon is drawn (outline, fill, bolt when charging, %). LiPo fitted 2026-12-23: charging
      on USB read 4131 mV (bolt shown), 79% off USB; unplugging USB keeps it running; PWR off and
      on work (a short tap doesn't switch on: hold ~2 s while it boots and latches). At a laptop's
      boot (USB power, no SOF yet) it showed the battery and flickered: now >= 4.17 V counts as USB
      on its own (only the charger holds the pin that high). Charging fix 2026-12-23 (the bolt went at
      95% with the red LED still on: CV phase): USB latched (also set by a fast rise, 60 mV / 4 s of a 1/2-smoothed reading (a charger lifted ~120 mV at 82%): a plain charger) until a fast drop (60 mV / 4 s) or the PC's SOF stops; on plugging in or out the % is held (light smoothing 5 s, then until < 10 mV change per 10 s, 10 s to 2 min) as the lift correction hit the wrong voltage (82% read 65%) and after unplugging the cell sags then recovers (dipped ~10%); % one way only (down on battery, up charging; free after boot, plug events, bolt change: it wobbled 83-85 by noise; correction checked 2026-12-23: 83-85% charging, settled 84% unplugged); full = USB + LiPo + >= 4.17 V latch: 100%, no bolt (a full cell idle on USB read 4179 mV, the same as the end of a charge with the red LED on: user chose this over the STAT wire for now); % table tops out at 4.15 V (a full cell rests at 4.15-4.18); LiPo =
      it once read < 4.10 V (kept in NVS "player"/"lipo"); charging = USB + LiPo until the voltage
      falls 25 mV over 2 min on USB (charger done, the board runs from the cell).
      % while charging: from mv minus the charger's lift (140 mV up to 4.15 V, tapering to 0 at
      4.2 V; measured 4131 mV charging = ~3.99 V at rest, 4159 = ~4.03 V).
      Browser colours (user's wish): folder icons yellow, tune notes light blue, USB plug green;
      at the top level the bar shows the card's volume label (read from the card in main.c:
      FF_USE_LABEL is 0 in IDF's FatFs) with a light purple SD card icon.
      3D look (2026-12-23, user: "looks great"): TouchDuino's glass style (opaque vertical
      gradients + 1 px white rims, grad() / rim() in ui.c); round buttons = pan head in a bevelled
      hole (ring lit from below, dome from above, shine; pressed: sinks 2 px, dome darkens via
      dome_press, as LVGL doesn't pass states to children). Next on the last tune wraps to the first.
      Case (boards/touch28/case, JazzzzX's from Printables, public domain; *.3mf git-ignored, user's wish 2026-12-23): modify_case.py
      (freecadcmd) makes touch28-case-top/lid.stl from the published STLs (frame: X across, Z
      along with USB at -Z, Y depth). User's changes 2026-12-23: USB opening +2 mm each side,
      +1 mm top and bottom; shell 10 mm deeper (split at y 14, past the openings); lid holes moved
      to the board's 41 x 60 mm (Waveshare 2D drawing; published lid had 38.8 x 58.3), 3.2 mm.
      PWR hole (next to the TF slot, x 25.15..27.95, y 7.5, z 6.66) 3.6 mm with a 6 mm x 1 mm recess
      inside for touch28-pwr-button.stl (top hat: brim 5.4 x 0.8, stem 3.2 x 2.8; switch at the wall).
      Printed and fitted 2026-12-23: "perfect", the button has no slack and stands out just enough;
      stand-offs M2.5 18 mm + 6 mm thread (6 + 6 was short); the LiPo rattles a little (pad it).
      Power off from the screen (user's wish 2026-12-23): ⏻ at the browser bar's right (Now became
      just ♪ for room; only there, user: not too easy to switch off) opens a power panel (lv_layer_top,
      opaque); Switch off calls power_off_request(), done by the power task as for a held PWR.
- [ ] Spectrum interface (not built yet). Full design in `boards/spectrum/README.md`; GAL sources and
      tests in `boards/spectrum/gal/`, schematic in `boards/spectrum/kicad/`. Agreed with the user:
      mailbox (bytes latched both ways, the ESP32 can't answer within a bus cycle); a loader that
      feeds the Z80 instructions (`LD (HL),n` / `INC HL`) through U4 with the ROM off and /WAIT,
      so the card copies a program from SD into the Spectrum's RAM and runs it (the user's idea:
      "like a divMMC"; no RAM or ROM on the card: don't propose that again); no AY mode, no
      pass-through, all through-hole DIP in sockets, pads for the DAC and the 3.3 V SD board
      (SD: 3V3 CS MOSI CLK MISO GND, square pad first, own 10k pull-ups; DAC: SCK BCK DIN LCK GND
      VIN, its SCK jumper grounds SCK). Ports 0x3F data, 0x7F status (D0 busy, D1 reply), fully
      decoded. Two GAL22V10 (user has loads), 74HCT573 (has), 74HC595 (bought 2026-12-20; HCT595
      in the new year: HC works but is out of spec with 3.3 V inputs), 2x 74HC4050 (due Tue
      2026-12-22), BC547 + BC327 for /ROMCS (680 R on a 48K: ~7 mA), Schottky from Spectrum 5 V
      (edge A3) to the ESP32 5V pin. Test order agreed: Spectrum to card first (BOOT jumper off,
      test program from TouchDuino), then replies, then the loader.
      KiCad 10.0.5 (kicad-cli). Schematic done 2026-12-20: made by gen_schematic.py,
      check_netlist.py checks every pin against its table; change the table and regenerate
      (the generator overwrites the schematic).
      2026-12-20: pins put back in plain order (D0-D7 on GPIO 4-7, 15-18 = P1 pins 4-11; DAC and
      SD on P2, so the firmware needs a build option for the card) and the schematic regenerated
      (KiCad had never saved it). A stripboard layout was tried and dropped (too many wires: the
      4050s mix inputs and outputs on both sides). An Interface 2 style EPROM instead of the
      loader was considered and dropped: the user wants the loader (program on the SD card).
      Breadboard dropped 2026-12-21 (user: "a million connections"; U1 programmed, U3 and the
      Spectrum breakout were wired): the PCB goes straight to order, with the zx-tang-hd boards
      and the HCT parts in the new year; if it doesn't work it is the test bed for rev 2. The
      test order stays the same on the PCB: stage 1 (mailbox, BOOT jumper off, U2 and U4 out of
      their sockets), then replies, then the loader (`boards/spectrum/breadboard.md` "Testing").
      Signature on the back (2026-12-21, user's wish, as on the ZXEightyZON): the Submeson Brain
      logo (footprint SBCLogo, copied from zxeightyzon/src/SBCLogo.pretty, silkscreen) with
      "VGM Sound Card rev 1.0 / Designed by Bambelweeny57 / for Submeson Brain Corporation",
      between the ESP32's header rows. `gen_pcb.py --signature` places it on the routed board,
      clears stitching vias from under it and refills (route_pcb.py leaves that area clear).
      Removing items through KiCad 10's Python binding breaks it for the rest of the run (types
      lost, crashes on board.Zones()): update items in place, and refill with kicad-cli
      (`pcb drc --refill-zones --save-board`).
      PCB laid out and routed 2026-12-20 with the user (boards/spectrum/README.md "PCB"): gen_pcb.py
      (placement table, user moved parts in KiCad and it was read back), route_pcb.py
      (Freerouting 2.6 needs Java 25: portable JRE in D:/Github/Tools/jre25, jar in
      D:/Github/Tools/freerouting), export_fab.py (Gerbers zip in kicad/fab). User's wishes:
      0.3 mm clearance, no vias by the edge connector, parts on the 0.1" grid, C3's label above.
      The approved routing is in the committed board: after placement-only changes that move no
      pads use `route_pcb.py --tracks-from <saved copy>` instead of rerouting. The user's chips:
      SN74HC595N (arrived 2026-12-20).
      ESP32 board (YD-ESP32-S3 type): rows 25.4 mm apart, 22 pins over 53.34 mm, board
      27.94 x 63.5 mm, antenna past the 3V3 end (user's dimension drawing images/d-1.jpg).
      WinCUPL's csim fails here ("could not open: &.abs"): use `boards/spectrum/gal/tools/galsim.py`.
      Separate firmwares (user's wish 2026-12-20): `esp32s3` = the standalone player, left as it
      is (default_envs, so plain `pio run` / upload touch only it); `spectrum` = the Spectrum card;
      `spectrum_test` = its stage 1 mailbox test. User's rule: anything Spectrum-specific lives in
      src/spectrum/ (and boards/spectrum/z80/ for the Z80 side), not in shared files. `VGM_CARD` (from
      `board_build.cmake_extra_args`) makes src/CMakeLists.txt include src/<card>/card.cmake,
      which lists the card's sources, its pin file (CARD_PINS, included by board.h) and files to
      build in; PlatformIO also needs `board_build.embed_files` for those. Later maybe cards for
      other computers with their own menu programs, added the same way. The shared player
      (vgmplay.cpp) has three hooks for cards, unused by the standalone: vgm_stop, vgm_played,
      vgm_started. Card firmware (2026-12-20, not tried on hardware): src/spectrum/card.c (card
      task on core 0: event queue of bytes / resets / tune ends, commands, folder listing, player
      task on core 1, loader at boot and reset; menu.bin built in, /spectrum.bin on the SD card
      instead if present) and mailbox.c (RXF interrupt reads and ACKs; replies shifted D7 first
      into U4, RCLK only while FULL is low, TXSET pulse; /RESET interrupt raises LOAD at once;
      loader feed with interrupts off in 256-byte stretches, 150 ms for the first byte = BOOT
      jumper off). Stage 1 test (mailbox_test.c: core 1 polls RXF and handshakes ACK, core 0 prints);
      its Spectrum side is boards/spectrum/z80/mailbox_test.asm (sjasmplus, run in that folder, writes
      mailbox_test.tap with a BASIC autorun loader; EMPTYTAP is needed because SAVETAP appends).
      Ran in ZEsarUX 48K (no card): it works, though the floating bus makes port 0x7F random there.
      Test steps in boards/spectrum/breadboard.md "Testing".
      Emulated card (2026-12-20, user's idea): tools/pc/cardemu.py = ZEsarUX (128K) as the
      Spectrum + the card's loader, menu and commands on the PC, tunes through the speakers via
      build/pc/vgmstream.exe (the engine as a PCM stream, zig-built). Commands in
      boards/spectrum/z80/PROTOCOL.md (H C E D P S T N B), menu in boards/spectrum/z80/menu.asm (self-contained: own
      IM 2, keyboard, print with the ROM font; menu.bin for the loader at 0x8000, menu.tap).
      The real firmware must implement the same protocol. ZEsarUX findings: step-mode `run`
      halves its speed (25 fps), and a breakpoint while running freely opens the debugger, so
      the mailbox is done by breakpoint actions (user vars VAR0-3 + FPEEK of RAM bank 6, which
      ZRCP writes through memory zone 0); ZRCP can't write the ROM; actions of several matching
      breakpoints run in turn (a PC change stops later PC conditions matching); after a reset
      the ROM's first opcode runs before breakpoints are checked (use PC=1); the 128's ROM
      clears bank 6 at boot; send-keys-event codes: ENTER 129, CAPS SHIFT 133, ASCII otherwise.

## Folders
- `boards/` (2026-12-22, user's wish): one folder per board for everything but the firmware:
  `standalone/` (DevKit wiring), `spectrum/` (was hardware/: README, breadboard.md, gal/, kicad/,
  and z80/ = the old spectrum/ folder: menu.asm, mailbox_test.asm, PROTOCOL.md), `touch28/`
  (README, lvgl_dep). The firmware stays in src/ and src/<card>/ (user: "src can stay as it is").
- `images/`: the user's photos for Claude to look at. Git-ignored (phone photos can hold location data).
- `vgm/`: VGM files. Git-ignored (copyrighted).
