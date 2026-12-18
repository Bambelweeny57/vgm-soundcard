// PC check for the sound card's YM2151 player (build: see tools/pc/README.md).
//   vgmrender in.vgm out.wav [seconds]
// Renders the YM2151 part with one ymfm chip (as ymfm intends) and again as the firmware does it
// (two halves, channels 0-3 and 4-7, summed, then the YM3012 rounding), compares them, prints each
// channel's peak level, and writes the one-chip version as a 16-bit stereo WAV at the chip's rate.
// SegaPCM (src/segapcm.h) is mixed in at PCM_SCALE when the tune has it.
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <vector>
#include "ymfm_opm.h"
#include "../../src/segapcm.h"

#ifndef PCM_SCALE
#define PCM_SCALE 1.3
#endif

static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

class host : public ymfm::ymfm_interface
{
};

class opm_part : public ymfm::ym2151
{
public:
    using ym2151::ym2151;
    void generate_channels(output_data &out, uint32_t mask)
    {
        m_fm.clock(mask);
        m_fm.output(out.clear(), 0, 32767, mask);
    }
};

// The same command handling and timing as src/vgmplay.cpp.
struct player {
    const std::vector<uint8_t> &vgm;
    host h;
    opm_part opm{ h };
    uint32_t p, loop_at, wait = 0, frac = 0, rate;
    bool playing = true;
    segapcm pcm;
    player(const std::vector<uint8_t> &v) : vgm(v)
    {
        uint32_t ver = u32(&vgm[8]);
        p = ver >= 0x150 && u32(&vgm[0x34]) ? 0x34 + u32(&vgm[0x34]) : 0x40;
        loop_at = u32(&vgm[0x1c]) ? 0x1c + u32(&vgm[0x1c]) : 0;
        opm.reset();
        pcm.reset(u32(&vgm[0x3c]));
        rate = opm.sample_rate(u32(&vgm[0x30]) & 0x3fffffff);
        playing = step();
    }
    bool step()
    {
        while (!wait) {
            if (p >= vgm.size())
                return false;
            uint8_t c = vgm[p];
            if (c == 0x54) {
                opm.write_address(vgm[p + 1]);
                opm.write_data(vgm[p + 2]);
                p += 3;
            } else if (c == 0x61) {
                wait = vgm[p + 1] | vgm[p + 2] << 8;
                p += 3;
            } else if (c == 0x62) {
                wait = 735, p++;
            } else if (c == 0x63) {
                wait = 882, p++;
            } else if ((c & 0xf0) == 0x70) {
                wait = (c & 15) + 1, p++;
            } else if ((c & 0xf0) == 0x80) {
                wait = c & 15, p++;
            } else if (c == 0x66) {
                if (!loop_at)
                    return false;
                p = loop_at;
            } else if (c == 0x67) {
                uint32_t len = u32(&vgm[p + 3]) & 0x7fffffff;
                if (vgm[p + 2] == 0x80)
                    pcm.load_block(&vgm[p + 7], len);
                p += 7 + len;
            } else if (c == 0xc0) {
                pcm.write(vgm[p + 1] | vgm[p + 2] << 8, vgm[p + 3]);
                p += 4;
            } else if (c >= 0x30 && c <= 0x3f) {
                p += 2;
            } else if ((c >= 0x40 && c <= 0x4e) || (c >= 0x50 && c <= 0x5f) || (c >= 0xa0 && c <= 0xbf)) {
                p += 3;
            } else if (c >= 0xc0 && c <= 0xdf) {
                p += 4;
            } else if (c >= 0xe0) {
                p += 5;
            } else {
                printf("Unknown command %02x at %x\n", c, p);
                return false;
            }
        }
        return true;
    }
    void advance()
    {
        for (frac += 44100; playing && frac >= rate; frac -= rate) {
            wait--;
            playing = step();
        }
    }
};

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: vgmrender in.vgm out.wav [seconds]\n");
        return 1;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f)
        return printf("can't open %s\n", argv[1]), 1;
    std::vector<uint8_t> vgm;
    for (int c; (c = fgetc(f)) != EOF;)
        vgm.push_back((uint8_t)c);
    fclose(f);
    double secs = argc > 3 ? atof(argv[3]) : 60;

    player one(vgm), a(vgm), b(vgm);
    std::vector<player *> chans;
    for (int ch = 0; ch < 8; ch++)
        chans.push_back(new player(vgm));
    uint32_t rate = one.rate, n = (uint32_t)(secs * rate);
    std::vector<int16_t> wav;
    wav.reserve(2 * (size_t)n);
    uint64_t differ = 0;
    int32_t peak_total = 0, peak_ch[8] = {};
    uint64_t at_limit[8] = {};
    int32_t peak_pcm = 0, peak_mix = 0, pcm_prev[2] = {}, pcm_cur[2] = {};
    for (uint32_t i = 0; i < n && one.playing; i++) {
        ymfm::ym2151::output_data o1, oa, ob, oc;
        one.opm.generate(&o1); // includes the YM3012 rounding
        a.opm.generate_channels(oa, 0x0f);
        b.opm.generate_channels(ob, 0xf0);
        for (int s = 0; s < 2; s++) {
            oa.data[s] += ob.data[s];
            int32_t m = oa.data[s] < 0 ? -oa.data[s] : oa.data[s];
            if (m > peak_total)
                peak_total = m;
        }
        oa.roundtrip_fp();
        if (oa.data[0] != o1.data[0] || oa.data[1] != o1.data[1])
            differ++;
        for (int ch = 0; ch < 8; ch++) {
            chans[ch]->opm.generate_channels(oc, 1u << ch);
            for (int s = 0; s < 2; s++) {
                int32_t m = oc.data[s] < 0 ? -oc.data[s] : oc.data[s];
                if (m > peak_ch[ch])
                    peak_ch[ch] = m;
                if (m >= 32767)
                    at_limit[ch]++;
            }
            chans[ch]->advance();
        }
        // SegaPCM makes one sample per two YM2151 samples: interpolate between them
        if (!(i & 1)) {
            pcm_prev[0] = pcm_cur[0], pcm_prev[1] = pcm_cur[1];
            pcm_cur[0] = pcm_cur[1] = 0;
            one.pcm.sample(pcm_cur[0], pcm_cur[1]);
        }
        for (int s = 0; s < 2; s++) {
            int32_t pc = (i & 1) ? (pcm_prev[s] + pcm_cur[s]) / 2 : pcm_prev[s];
            int32_t m = pc < 0 ? -pc : pc;
            if (m > peak_pcm)
                peak_pcm = m;
            double mix = o1.data[s] + pc * PCM_SCALE;
            if (std::abs(mix) > peak_mix)
                peak_mix = (int32_t)std::abs(mix);
            mix = mix > 32767 ? 32767 : mix < -32768 ? -32768 : mix;
            wav.push_back((int16_t)mix);
        }
        one.advance();
        a.advance();
        b.advance();
    }
    uint32_t frames = (uint32_t)(wav.size() / 2);
    printf("%u samples at %u Hz (%.1f s)\n", frames, rate, (double)frames / rate);
    printf("one chip vs two halves: %llu samples differ\n", (unsigned long long)differ);
    printf("peak of the sum before the DAC rounding: %d\n", peak_total);
    for (int ch = 0; ch < 8; ch++)
        printf("channel %d: peak %6d, samples at the 16-bit limit %llu\n", ch, peak_ch[ch],
               (unsigned long long)at_limit[ch]);

    FILE *w = fopen(argv[2], "wb");
    uint32_t bytes = frames * 4;
    uint8_t hdr[44] = { 'R', 'I', 'F', 'F' };
    auto put32 = [&](int at, uint32_t v) { memcpy(hdr + at, &v, 4); };
    auto put16 = [&](int at, uint16_t v) { memcpy(hdr + at, &v, 2); };
    put32(4, 36 + bytes);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, 2);
    put32(24, rate);
    put32(28, rate * 4);
    put16(32, 4);
    put16(34, 16);
    memcpy(hdr + 36, "data", 4);
    put32(40, bytes);
    fwrite(hdr, 1, 44, w);
    fwrite(wav.data(), 2, wav.size(), w);
    fclose(w);
    printf("SegaPCM: ROM %u KB, peak %d; mix peak %d (PCM x%.2f)\n", one.pcm.rom_size / 1024, peak_pcm, peak_mix,
           (double)PCM_SCALE);
    printf("wrote %s\n", argv[2]);
    return 0;
}
