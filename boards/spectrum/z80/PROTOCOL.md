# The card's commands (version 1)

How the Spectrum's menu (`menu.asm`) talks to the card. The emulated card
(`tools/pc/cardemu.py`) and the card's firmware (`pio run -e spectrum`, `src/spectrum/card.c`)
both do all of this.

## Bytes

The mailbox moves one byte at a time (see `boards/spectrum/README.md`):

```
send:   in a,(0x7F) / and 1 / jr nz,send / ld a,b / out (0x3F),a     ; D0 = 1: the card is busy
recv:   in a,(0x7F) / and 2 / jr z,recv / in a,(0x3F)                ; D1 = 1: a reply is waiting
```

A command is one letter, sometimes followed by a 16-bit number (low byte first). The card answers
some commands with a reply of fixed form, which the Spectrum reads in full before it sends the next
command. Use `IN A,(n)` to read: the emulated card puts its answers into A.

Before `H` the menu reads any byte already waiting (D1 set): with the BOOT jumper off, the card's
loader can leave its first byte in the reply latch, as nothing takes it.

A **string** is a length byte, then that many characters, at most 32: plain ASCII (32-126), ready
to print. The card shortens names and swaps other characters for `?`, so the Spectrum never has to.

## Commands

| Send | Reply | |
|------|-------|-|
| `H` | version (1), string: the card's name | Hello. The card goes to the SD card's top folder. |
| `C` | count (16 bits), string: the folder's path | The entries in the current folder. A long path keeps its end: `...Sonic the Hedgehog 2`. |
| `E` n | type, string: the name | Entry n of the current folder: folders first, then tunes, each in name order. Type 0 = tune (name without `.vgm` / `.vgz`), 1 = folder (name ends in `/`), 0xFF = no such entry. |
| `D` n | result, entry (16 bits) | Go into folder n; n = 0xFFFF goes up one. Result 0 = done, 1 = not a folder, or already at the top. Going up, entry is the folder just left, so the menu can select it again; going in it is 0. |
| `P` n | result | Play tune n of the current folder. 0 = playing, 1 = can't (not a tune, or nothing the engine plays). Loading can take a while: wait up to 20 s. |
| `S` | 0 | Stop. |
| `T` | playing, tune number, seconds (16 bits) | What's going on. Playing 1 = a tune is playing. The tune number goes up by one for each tune started (it wraps at 256), so the menu knows when to ask `N`. When a tune ends, the card starts the next one in its folder, as the standalone player does. |
| `N` | string: title, string: chips, length in seconds (16 bits) | The tune playing: the GD3 tag's English title (or the file name), the chips (`YM2151 + SegaPCM`), and how long it plays with its loop played once. |
| `B` | none | The Spectrum is going to BASIC (`JP 0`): it isn't a reset, so the card doesn't load the menu. |

The menu asks `T` twice a second, and `N` when the tune number changes.

## The menu

`menu.asm` builds `menu.bin` (for the card's loader, to run at 0x8000) and `menu.tap` (to try it
from tape with the BOOT jumper off). It uses nothing of the ROM but its font, so it runs straight
after the loader, on a 48K, a 128 or a +2A/+3 (it pages in the 48K ROM and RAM 0).

| Keys | |
|------|-|
| Q / A, or 7 / 6 | up / down (held, they repeat) |
| O / P | a page up / down |
| ENTER or 8 | play the tune, or open the folder |
| 0 or 5 | back to the folder above |
| SPACE | stop |
| BREAK (CAPS SHIFT + SPACE) | to BASIC (the 128's menu on a 128) |
