// Sega PCM (315-5218): 16 channels playing 8-bit unsigned samples from ROM, each with its own left
// and right volume, pitch step, end address and loop. Runs at clock / 128 (31250 Hz at 4 MHz).
// Written for this project from how MAME's segapcm.cpp (BSD-3-Clause, Hiro-shi) behaves; used by
// the firmware (src/vgmplay.cpp) and the PC renderer (tools/pc/vgmrender.cpp).
//
// Registers, 8 bytes per channel at ch * 8 and ch * 8 + 0x80 in the chip's 2 KB RAM:
//   0x02 / 0x03  volume left / right (7 bits)    0x84 / 0x85  current address bits 8-15 / 16-23
//   0x04 / 0x05  loop address bits 8-15 / 16-23  0x86  bit 0 channel off, bit 1 no loop, bits 4+ bank
//   0x06         end address (bits 16-23)        0x07  address step (pitch)
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>

struct segapcm {
    uint8_t ram[0x800];
    uint8_t low[16]; // address bits 0-7, kept outside the RAM as on the chip
    uint8_t *rom = nullptr;
    uint32_t rom_size = 0, rom_mask = 0;
    uint32_t intf = 0; // VGM header 0x3C: bank shift (bits 0-3) and bank mask (bits 16-23)
    int bankshift = 0, bankmask = 0;
    void *(*alloc)(size_t) = malloc; // the firmware puts the ROM in PSRAM

    void reset(uint32_t interface)
    {
        memset(ram, 0xff, sizeof ram);
        memset(low, 0, sizeof low);
        free(rom);
        rom = nullptr;
        rom_size = rom_mask = 0;
        intf = interface;
        update_bank();
    }

    void update_bank()
    {
        bankshift = intf & 0xf;
        int mask = (intf >> 16) & 0xff;
        if (!mask)
            mask = 0x70;
        bankmask = rom_mask ? mask & (rom_mask >> bankshift) : mask;
    }

    void write(uint32_t offset, uint8_t data) { ram[offset & 0x7ff] = data; }

    // A VGM data block of type 0x80: total ROM size, start address, then the bytes.
    bool load_block(const uint8_t *block, uint32_t len)
    {
        if (len < 8)
            return false;
        uint32_t total = block[0] | block[1] << 8 | block[2] << 16 | (uint32_t)block[3] << 24;
        uint32_t start = block[4] | block[5] << 8 | block[6] << 16 | (uint32_t)block[7] << 24;
        if (!rom) {
            uint32_t size = 1;
            while (size < total)
                size <<= 1;
            rom = (uint8_t *)alloc(size);
            if (!rom)
                return false;
            memset(rom, 0x80, size); // unloaded ROM reads as silence
            rom_size = size;
            rom_mask = size - 1;
            update_bank();
        }
        len -= 8;
        if (start >= rom_size)
            return false;
        if (len > rom_size - start)
            len = rom_size - start;
        memcpy(rom + start, block + 8, len);
        return true;
    }

    // One output sample (31250 Hz at 4 MHz), added to left and right.
    void sample(int32_t &left, int32_t &right)
    {
        if (!rom)
            return;
        for (int ch = 0; ch < 16; ch++) {
            uint8_t *regs = ram + 8 * ch;
            if (regs[0x86] & 1)
                continue;
            uint32_t offset = (uint32_t)(regs[0x86] & bankmask) << bankshift;
            uint32_t addr = (uint32_t)regs[0x85] << 16 | regs[0x84] << 8 | low[ch];
            if ((addr >> 16) == (uint32_t)((regs[6] + 1) & 0xff)) { // reached the end
                if (regs[0x86] & 2) {
                    regs[0x86] |= 1;
                    low[ch] = 0;
                    continue;
                }
                addr = (uint32_t)regs[5] << 16 | regs[4] << 8;
            }
            int v = (int)rom[(offset + (addr >> 8)) & rom_mask] - 0x80;
            left += v * (regs[2] & 0x7f);
            right += v * (regs[3] & 0x7f);
            addr = (addr + regs[7]) & 0xffffff;
            regs[0x84] = addr >> 8;
            regs[0x85] = addr >> 16;
            low[ch] = addr;
        }
    }
};
