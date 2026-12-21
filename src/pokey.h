// Atari POKEY (C012294): the sound part. Four channels, each a divider counting down on one of three
// clocks (1.79 MHz, 64 kHz or 15 kHz, all from the machine clock), whose underflows flip the
// channel's output bit or sample a noise generator. Written for this project from the chip's
// documented behaviour (Atari's POKEY data sheet, the Altirra Hardware Reference Manual); used by
// the SAP player (src/sap.cpp) on the firmware and the PC.
//
// Event driven: instead of stepping every machine cycle (1.77 million a second per chip), it jumps
// from one channel underflow to the next and adds up the output level over time, so a sample is
// the average over its 32 machine cycles (output rate = machine clock / 32: 55420 Hz on PAL).
//
// Registers (write): 0/2/4/6 AUDF1-4 dividers, 1/3/5/7 AUDC1-4 (bits 7-5 distortion, bit 4 volume
// only, bits 3-0 volume), 8 AUDCTL, 9 STIMER (restarts the dividers), 0x0E IRQEN. Read: 0x0A
// RANDOM, 0x0E IRQST. Timer interrupts: channels 1, 2 and 4 underflowing (IRQEN bits 0, 1, 2).
//   AUDCTL bit 7: 9-bit noise instead of 17-bit    bit 3: ch 3 + 4 joined (16 bits, 4 the high byte)
//          bit 6: ch 1 at 1.79 MHz                 bit 2: ch 1 high-passed by ch 3
//          bit 5: ch 3 at 1.79 MHz                 bit 1: ch 2 high-passed by ch 4
//          bit 4: ch 1 + 2 joined                  bit 0: 15 kHz base clock instead of 64 kHz
#pragma once
#include <cstdint>
#include <cstring>

// The emulation's hot functions run from internal RAM on the ESP32 (not from flash through the cache)
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define SAP_HOT IRAM_ATTR
#else
#define SAP_HOT
#endif

namespace sap {

#define POKEY_CYCLES 32 // machine cycles per output sample

// The noise generators: shift registers clocked every machine cycle, so their bit at machine
// cycle t is table[t mod length]. Shared by all chips.
struct polys {
    uint8_t p4[15], p5[31], p9[511];
    uint32_t p5_ones; // 1 bits in p5 (16: a maximal 5-bit sequence)
    uint8_t p17[(131071 + 7) / 8]; // one bit each
    bool built = false;

    static int lfsr(uint8_t *out, int bits, int tap, bool packed)
    {
        uint32_t s = (1u << bits) - 1, len = (1u << bits) - 1;
        for (uint32_t i = 0; i < len; i++) {
            int b = s & 1;
            if (packed)
                out[i >> 3] = (uint8_t)((out[i >> 3] & ~(1 << (i & 7))) | b << (i & 7));
            else
                out[i] = (uint8_t)b;
            uint32_t fb = (s ^ s >> tap) & 1;
            s = s >> 1 | fb << (bits - 1);
        }
        return (int)len;
    }
    void build()
    {
        if (built)
            return;
        // x^4+x^3+1, x^5+x^3+1, x^9+x^4+1, x^17+x^5+1: all of maximal length (checked by tools/pc/saprender)
        lfsr(p4, 4, 1, false);
        lfsr(p5, 5, 2, false);
        p5_ones = 0;
        for (uint8_t b : p5)
            p5_ones += b;
        lfsr(p9, 9, 5, false);
        lfsr(p17, 17, 12, true);
        built = true;
    }
    int bit17(uint32_t t) const
    {
        uint32_t i = t % 131071;
        return p17[i >> 3] >> (i & 7) & 1;
    }
};
extern polys poly;

struct pokey {
    uint8_t audf[4], audc[4], audctl;
    uint8_t out[4]; // the channels' output bits
    uint8_t hp[2];  // the high-pass flip-flops of ch 1 and 2 (set from ch 1 / 2 when ch 3 / 4 underflow)
    bool running[4];
    bool live[4];     // running, and its underflows matter now (else it is caught up later: catch_up())
    uint32_t next[4]; // machine cycle of each channel's next underflow
    uint32_t now;     // machine cycles done
    uint32_t sample_end, acc;
    int level; // the output now: 8 x the audible channels' volumes (0 to 480), plus extra
    int extra; // other sound mixed in on this side (COVOX, console speaker), in the same units
    uint8_t irqen, irq; // enabled timer interrupts; those pending (IRQST reads them as 0 bits)

    int32_t buf[512]; // finished samples: level x cycles over each sample
    int count;

    void reset()
    {
        poly.build();
        memset(audf, 0, sizeof audf);
        memset(audc, 0, sizeof audc);
        audctl = 0;
        memset(out, 0, sizeof out);
        memset(hp, 0, sizeof hp);
        now = acc = 0;
        sample_end = POKEY_CYCLES;
        level = extra = 0;
        count = 0;
        irqen = irq = 0;
        for (int c = 0; c < 4; c++) {
            running[c] = true;
            next[c] = period(c);
        }
        joins();
        update_live();
    }

    bool joined01() const { return audctl & 0x10; }
    bool joined23() const { return audctl & 0x08; }

    uint32_t period(int c) const;

    // In 16-bit mode the low channel only feeds the high one: it makes no events of its own.
    void joins()
    {
        bool want[4] = { !joined01(), true, !joined23(), true };
        for (int c = 0; c < 4; c++) {
            if (want[c] && !running[c])
                next[c] = now + period(c);
            running[c] = want[c];
        }
    }

    int audible() const;

    // Which channels' underflows matter: those heard as tones or noise, those with a timer
    // interrupt and those in a high-pass filter. The rest (silent, or volume-only as in sample
    // players) make no events and are caught up in one go when a register changes.
    void update_live();
    void skip(int c, uint32_t t);
    void catch_up(uint32_t t);

    void underflow(int c);

    // Runs the chip up to machine cycle t, finishing samples into buf as it goes.
    void run(uint32_t t);

    // The machine cycle of the next underflow of a timer whose interrupt is enabled (far ahead if none).
    uint32_t next_irq() const;

    // A register write at machine cycle t (not before the last one).
    void write(uint32_t t, int reg, uint8_t v);

    // Sound from outside the chip (COVOX, the console speaker) changing at machine cycle t.
    void set_extra(uint32_t t, int v)
    {
        run(t);
        extra = v;
        level = audible();
    }

    uint8_t random(uint32_t t) const
    {
        uint8_t r = 0;
        for (int i = 0; i < 8; i++)
            r |= (audctl & 0x80 ? poly.p9[(t + i) % 511] : poly.bit17(t + i)) << (7 - i);
        return r;
    }
};

} // namespace sap
