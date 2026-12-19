// PC check for the sound card's VGM engine (build: see tools/pc/README.md).
//   vgmrender in.vgm out.wav [seconds]
// Plays the tune through src/engine.cpp twice: with one part (all FM channels together) and with
// two parts, as the firmware does on its two cores. Checks that both give the same samples, prints
// the peak levels of the FM chip, the other chips and the mix, and writes the mix as a 16-bit stereo
// WAV at the engine's rate (no filter and no automatic level, unlike the firmware). The input must be
// unpacked (.vgm, not .vgz).
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <vector>
#include "../../src/engine.h"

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

    auto *one = new vgm::part, *a = new vgm::part, *b = new vgm::part;
    if (!one->start(vgm.data(), vgm.size(), 0, 0, 1) || !a->start(vgm.data(), vgm.size(), 0, 0, 2) ||
        !b->start(vgm.data(), vgm.size(), 0, 1, 2))
        return printf("nothing the engine can play in %s\n", argv[1]), 1;
    char chips[80];
    uint32_t rate = one->rate, n = (uint32_t)(secs * rate);
    printf("%s at %u Hz\n", one->hd.chips(chips, sizeof chips), rate);
    vgm::part *single[1] = { one }, *both[2] = { a, b };
    std::vector<int16_t> wav;
    uint64_t differ = 0, clipped = 0;
    float peak_fm = 0, peak_extra = 0, peak_mix = 0;
    while (wav.size() < 2 * (size_t)n && one->playing) {
        one->render();
        a->render();
        b->render();
        for (int i = 0; i < FRAMES && wav.size() < 2 * (size_t)n; i++) {
            float m1[2], m2[2];
            vgm::mix(single, 1, i, m1);
            vgm::mix(both, 2, i, m2);
            if (m1[0] != m2[0] || m1[1] != m2[1])
                differ++;
            for (int s = 0; s < 2; s++) {
                float ex = fabsf(one->extra[2 * i + s]), fm = fabsf(m1[s] - one->extra[2 * i + s]);
                peak_extra = ex > peak_extra ? ex : peak_extra;
                peak_fm = fm > peak_fm ? fm : peak_fm;
                peak_mix = fabsf(m1[s]) > peak_mix ? fabsf(m1[s]) : peak_mix;
                long v = lrintf(m1[s]);
                if (v > 32767 || v < -32768)
                    clipped++;
                wav.push_back((int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v));
            }
        }
    }
    uint32_t frames = (uint32_t)(wav.size() / 2);
    printf("%u samples (%.1f s)%s\n", frames, (double)frames / rate, one->ok ? "" : ", stopped by an error");
    printf("one part vs two parts: %llu samples differ\n", (unsigned long long)differ);
    printf("peak: FM %.0f, other chips %.0f, mix %.0f (clipped %llu)\n", peak_fm, peak_extra, peak_mix,
           (unsigned long long)clipped);

    FILE *w = fopen(argv[2], "wb");
    if (!w)
        return printf("can't write %s\n", argv[2]), 1;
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
    printf("wrote %s\n", argv[2]);
    for (auto *p : { one, a, b })
        p->stop();
    return 0;
}
