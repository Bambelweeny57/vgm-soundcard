// Plays a tune through the firmware's engine (src/engine.cpp) as a stream, for the emulated card
// (tools/pc/cardemu.py). Build: see tools/pc/README.md.
//   vgmstream [loops] < tune.vgm > pcm
// Reads an unpacked .vgm from stdin. Writes one text line, "<rate> <chips>\n", then 16-bit stereo
// samples at that rate until the tune ends (played with the given number of loops, 1 like the
// firmware). One engine part, no filter, a fixed level in place of the firmware's automatic one.
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "../../src/engine.h"

#define LEVEL 0.7f

int main(int argc, char **argv)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    int loops = argc > 1 ? atoi(argv[1]) : 1;
    std::vector<uint8_t> vgm;
    uint8_t buf[65536];
    for (size_t n; (n = fread(buf, 1, sizeof buf, stdin)) > 0;)
        vgm.insert(vgm.end(), buf, buf + n);

    auto *p = new vgm::part;
    if (!p->start(vgm.data(), vgm.size(), loops, 0, 1)) {
        printf("0 none\n");
        return 1;
    }
    char chips[80];
    printf("%u %s\n", p->rate, p->hd.chips(chips, sizeof chips));
    fflush(stdout);

    vgm::part *parts[1] = { p };
    int16_t out[2 * FRAMES];
    while (p->playing) {
        p->render();
        for (int i = 0; i < FRAMES; i++) {
            float m[2];
            vgm::mix(parts, 1, i, m);
            for (int s = 0; s < 2; s++) {
                long v = lrintf(m[s] * LEVEL);
                out[2 * i + s] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            }
        }
        if (fwrite(out, 4, FRAMES, stdout) != FRAMES)
            break;                  // the card stopped the tune
    }
    p->stop();
    return 0;
}
