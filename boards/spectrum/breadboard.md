# Breadboard, stage 1: Spectrum to card

Just enough to send bytes from the Spectrum to the ESP32: `OUT (0x3F),A` on the Spectrum, the
byte appears on the ESP32, and `IN A,(0x7F)` shows whether the card has taken it. The test
program is loaded from TouchDuino. No U2, no 595, no loader yet: the Spectrum's ROM, /WAIT and
/ROMCS are not touched.

Chips: U1 (GAL22V10 programmed with `gal/src/mailbox.jed`), U3 (74HCT573), U5 and U6 (74HC4050).
Pin numbers are the chips' own (pin 1 by the notch, counting down one side and up the other).

**Unplug the DAC and SD boards from the ESP32 first.** The standalone player has them on GPIO
4-6 and 10-13, which the card uses for D0-D2 and /RESET.

**Switch the Spectrum off while wiring.** The ESP32 runs from its own USB cable for now: don't
join the Spectrum's +5V to the ESP32's 5V pin (the card will use a diode for that).

## Power rails

| Rail | From | To |
|------|------|----|
| +5V | Spectrum +5V | U1 pin 24, U3 pin 20 |
| 3V3 | ESP32 3V3 pin | U5 pin 1, U6 pin 1 |
| GND | Spectrum 0V and ESP32 GND (join them) | U1 pin 12, U3 pins 1 and 10, U5 pin 8, U6 pin 8 |

A 100 nF capacitor from each chip's power pin to GND, as close as it fits.

## U1, GAL (mailbox), 5 V

| Pin | Goes to | | Pin | Goes to |
|-----|---------|-|-----|---------|
| 1-8 | Spectrum A0-A7 (pin 1 = A0) | | 13 | Spectrum /RESET |
| 9 | Spectrum /IORQ | | 14 | ESP32 GPIO 46, and 10k to GND |
| 10 | Spectrum /RD | | 15 | GND for now (later U2 pin 17) |
| 11 | Spectrum /WR | | 16 | U3 pin 11 |
| 12 | GND | | 17 | U6 pin 7 |
| 24 | +5V | | 18 | Spectrum D0 |
| | | | 19 | Spectrum D1 |
| | | | 20-23 | nothing |

## U3, 74HCT573, 5 V

| Pin | Goes to | | Pin | Goes to |
|-----|---------|-|-----|---------|
| 1 | GND | | 20 | +5V |
| 2-9 | Spectrum D0-D7 (pin 2 = D0) | | 19-12 | Q0-Q7 to the 4050s, below |
| 10 | GND | | 11 | U1 pin 16 |

## U5, 74HC4050, 3.3 V: D0-D5

Each line: a 573 output goes into the 4050, and the 4050 output goes to the ESP32.

| In (pin) | from | Out (pin) | to ESP32 |
|----------|------|-----------|----------|
| 3 | U3 pin 19 (Q0) | 2 | GPIO 4 |
| 5 | U3 pin 18 (Q1) | 4 | GPIO 5 |
| 7 | U3 pin 17 (Q2) | 6 | GPIO 6 |
| 9 | U3 pin 16 (Q3) | 10 | GPIO 7 |
| 11 | U3 pin 15 (Q4) | 12 | GPIO 15 |
| 14 | U3 pin 14 (Q5) | 15 | GPIO 16 |

Pin 1 to 3V3, pin 8 to GND, pins 13 and 16 nothing.

## U6, 74HC4050, 3.3 V: D6, D7 and the signals

| In (pin) | from | Out (pin) | to ESP32 |
|----------|------|-----------|----------|
| 3 | U3 pin 13 (Q6) | 2 | GPIO 17 |
| 5 | U3 pin 12 (Q7) | 4 | GPIO 18 |
| 7 | U1 pin 17 (RXF) | 6 | GPIO 8 |
| 9 | GND for now (later FULL, U2 pin 19) | 10 | GPIO 9 |
| 11 | Spectrum /RESET | 12 | GPIO 10 |
| 14 | GND (spare gate) | 15 | nothing |

Pin 1 to 3V3, pin 8 to GND, pins 13 and 16 nothing.

## Wires from the Spectrum breakout (21)

A0-A7, /IORQ, /RD, /WR, /RESET, D0-D7, +5V, 0V. /RESET goes to two places (U1 pin 13 and U6
pin 11), and D0 and D1 to two places each (U3 and U1): use a breadboard row to split them.

## Before switching on

- No 5 V on any ESP32 pin: only the 4050 outputs and GND go to it.
- U5 and U6 run from 3V3, U1 and U3 from 5 V.
- The ESP32's GND and the Spectrum's 0V are joined.

## Testing

1. Flash the test firmware with the ESP32 on its own USB, and nothing from the Spectrum connected:
   `pio run -e spectrum_test -t upload --upload-port COM12`, then `pio device monitor -p COM12`.
   It prints `VGM sound card, Spectrum stage 1: mailbox test` and the levels of RXF, FULL and
   /RESET. While the Spectrum is off they can read anything, and it may print `Spectrum reset`.
2. Switch the Spectrum on and load `boards/spectrum/z80/mailbox_test.tap` from TouchDuino (`LOAD ""`).
   The monitor prints `Spectrum reset` as the Spectrum starts, and the Spectrum shows
   `Port 7F: xx  busy no  reply no`. The hex value xx changes on its own: D2-D7 aren't driven
   by anything, so only busy (D0) and reply (D1) mean something.
3. Press a key: the Spectrum shows `Sent: 61 "a"` and the monitor shows `0x61  97  'a'`.
4. Press ENTER: the Spectrum sends 65536 bytes 0, 1, ..., 255, 0, ... as fast as the card takes
   them and shows how many frames (1/50 s) that took. The monitor shows the first 16 bytes, then
   `Run of 65536 bytes in ... ms (... bytes/s), 0 out of sequence`.

What goes wrong, and where to look:

| You see | Check |
|---------|-------|
| `busy yes` all the time, and keys say `Card busy: byte not sent` | RXF stuck high: ACK (GPIO 46 to U1 pin 14), or the ESP32 isn't running the test firmware |
| `reply yes`, or busy and reply flicker | U1 isn't driving D0 and D1: its pins 1-11, pin 15 to GND, and whether it is programmed |
| The monitor prints `RXF stayed high after ACK` | ACK: GPIO 46 to U1 pin 14 |
| Bytes arrive with some bits wrong, or `out of sequence` counts | D0-D7 between the Spectrum, U3, U5/U6 and the ESP32 |
| Nothing arrives, and `busy no` | LE (U1 pin 16 to U3 pin 11), RXF (U1 pin 17, U6 pin 7, U6 pin 6, GPIO 8) |
