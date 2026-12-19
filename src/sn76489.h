// SN76489 / Sega VDP PSG: three square-wave channels and a noise channel, 4-bit volume in 2 dB
// steps. Written for this project. It counts at clock / 16 (224 kHz on the Mega Drive): every
// count is simulated and averaged over each output sample, which keeps high notes clean.
#pragma once
#include <cstdint>

struct sn76489 {
    uint16_t tone[3];
    uint8_t vol[4] = { 15, 15, 15, 15 }; // attenuation, 15 = off
    uint8_t noise_ctl = 0, latch = 0;
    uint16_t count[4] = {};
    int8_t out[4] = { 1, 1, 1, 1 }; // square outputs, +1 / -1 (noise: LFSR bit 0 as +1 / -1)
    uint16_t lfsr = 0x8000, feedback = 0x0009;
    uint8_t width = 16;
    uint32_t step = 0, frac = 0; // clock / 16 counts per output sample, as 16.16 fixed point
    int32_t level[16];

    // clock: from the VGM header; feedback / width: header 0x28 / 0x2A (0 = Sega defaults)
    void reset(uint32_t clock, uint32_t rate, uint16_t fb, uint8_t w)
    {
        *this = sn76489();
        feedback = fb ? fb : 0x0009;
        width = w ? w : 16;
        lfsr = 1 << (width - 1);
        step = (uint32_t)(((uint64_t)clock << 16) / 16 / rate);
        double v = 4096; // one channel at full volume; four together stay well inside 16 bits
        for (int i = 0; i < 15; i++, v /= 1.2589254) // 2 dB per step
            level[i] = (int32_t)v;
        level[15] = 0;
    }

    void write(uint8_t d)
    {
        if (d & 0x80) {
            latch = (d >> 4) & 7;
            set(d & 0x0f, true);
        } else {
            set(d & 0x3f, false);
        }
    }

    void set(uint8_t data, bool low)
    {
        int ch = latch >> 1;
        if (latch & 1) {
            vol[ch] = data & 0x0f;
        } else if (ch < 3) {
            tone[ch] = low ? (tone[ch] & 0x3f0) | (data & 0x0f) : (tone[ch] & 0x00f) | (data & 0x3f) << 4;
        } else {
            noise_ctl = data & 7;
            lfsr = 1 << (width - 1); // writing the noise register resets the noise
        }
    }

    // One output sample (mono, both sides the same on the Mega Drive), added to left and right.
    void sample(int32_t &left, int32_t &right)
    {
        frac += step;
        uint32_t n = frac >> 16;
        frac &= 0xffff;
        if (!n)
            n = 1;
        int32_t sum = 0;
        for (uint32_t t = 0; t < n; t++) {
            for (int ch = 0; ch < 3; ch++) {
                if (tone[ch] <= 1) { // period 0 or 1: a steady level (used for sample playback)
                    out[ch] = 1;
                    continue;
                }
                if (--count[ch] == 0 || count[ch] > tone[ch]) {
                    count[ch] = tone[ch];
                    out[ch] = -out[ch];
                    if (ch == 2 && (noise_ctl & 3) == 3 && out[2] > 0)
                        shift_noise();
                }
            }
            if ((noise_ctl & 3) != 3 && (--count[3] == 0 || count[3] > (0x10 << (noise_ctl & 3)))) {
                count[3] = 0x10 << (noise_ctl & 3);
                out[3] = -out[3];
                if (out[3] > 0)
                    shift_noise();
            }
            for (int ch = 0; ch < 3; ch++)
                sum += out[ch] * level[vol[ch]];
            sum += (lfsr & 1 ? 1 : -1) * level[vol[3]];
        }
        sum /= (int32_t)n;
        left += sum;
        right += sum;
    }

    void shift_noise()
    {
        uint16_t in;
        if (noise_ctl & 4) { // white noise: parity of the tapped bits
            uint16_t x = lfsr & feedback;
            x ^= x >> 8;
            x ^= x >> 4;
            x ^= x >> 2;
            x ^= x >> 1;
            in = x & 1;
        } else { // periodic
            in = lfsr & 1;
        }
        lfsr = (lfsr >> 1) | in << (width - 1);
    }
};
