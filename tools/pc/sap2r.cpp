// Makes a SAP type R file (POKEY registers dump) from another SAP tune, by playing it with our
// player and taking the registers at the end of every frame (build: see tools/pc/README.md).
//   sap2r in.sap out.sap [song] [seconds]
// song is 0-based (default 0); seconds defaults to the song's TIME (+5 s if it loops, for the
// fade) or 180. Only POKEY registers 0-8 survive: timer interrupts, STIMER, sample players (D, S
// tunes that change the registers many times a frame), COVOX and the console speaker don't.
// For B and C tunes, whose player runs once a frame, the dump plays much like the original.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "../../src/sap.h"

struct capture {
    uint8_t regs[2][9] = {};
    uint32_t frame_cycles = 0, next_end = 0;
    int chips = 1;
    std::vector<uint8_t> dump;

    void frame_ends_before(uint32_t t) // every frame that ends at or before t
    {
        while (next_end <= t) {
            for (int n = 0; n < chips; n++)
                dump.insert(dump.end(), regs[n], regs[n] + 9);
            next_end += frame_cycles;
        }
    }
    static void hook(void *ctx, uint32_t cycle, int chip, int reg, uint8_t v)
    {
        capture &c = *(capture *)ctx;
        c.frame_ends_before(cycle);
        c.regs[chip][reg] = v;
    }
};

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: sap2r in.sap out.sap [song] [seconds]\n");
        return 1;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f)
        return printf("can't open %s\n", argv[1]), 1;
    std::vector<uint8_t> file;
    for (int c; (c = fgetc(f)) != EOF;)
        file.push_back((uint8_t)c);
    fclose(f);
    int song = argc > 3 ? atoi(argv[3]) : 0;
    auto *sp = new sap::player;
    if (!sp->load(file.data(), file.size()))
        return printf("%s\n", sp->error), 1;
    if (sp->inf.covox)
        printf("warning: COVOX samples are lost in a registers dump\n");
    const sap::info &inf = sp->inf;
    double secs = argc > 4 ? atof(argv[4]) : inf.time[song] > 0 ? inf.time[song] + (inf.loop[song] ? 5 : 0) : 180;

    capture cap;
    cap.frame_cycles = inf.fastplay * 114;
    cap.next_end = cap.frame_cycles;
    cap.chips = inf.stereo ? 2 : 1;
    sp->pokey_write = capture::hook;
    sp->pokey_ctx = &cap;
    if (!sp->start(song))
        return printf("%s\n", sp->error), 1;
    uint64_t want = (uint64_t)(secs * sp->rate);
    for (uint64_t done = 0; done < want && sp->ok; done += FRAMES)
        sp->render();
    if (!sp->ok)
        printf("warning: the player stopped: %s\n", sp->error);
    uint32_t frames = (uint32_t)(secs * sp->clock / cap.frame_cycles);
    cap.frame_ends_before((uint32_t)((uint64_t)frames * cap.frame_cycles));
    cap.dump.resize((size_t)frames * 9 * cap.chips);

    FILE *o = fopen(argv[2], "wb");
    if (!o)
        return printf("can't write %s\n", argv[2]), 1;
    fprintf(o, "SAP\r\n");
    if (*inf.author)
        fprintf(o, "AUTHOR \"%s\"\r\n", inf.author);
    fprintf(o, "NAME \"%s (registers)\"\r\n", inf.name);
    if (*inf.date)
        fprintf(o, "DATE \"%s\"\r\n", inf.date);
    fprintf(o, "TYPE R\r\n");
    if (inf.stereo)
        fprintf(o, "STEREO\r\n");
    if (inf.ntsc)
        fprintf(o, "NTSC\r\n");
    if (inf.fastplay != (inf.ntsc ? 262 : 312))
        fprintf(o, "FASTPLAY %d\r\n", inf.fastplay);
    double t = frames * (double)cap.frame_cycles / sp->clock;
    if (inf.time[song] > 0)
        t = inf.time[song] < t ? inf.time[song] : t;
    int ms = (int)(t * 1000 + 0.5);
    fprintf(o, "TIME %02d:%02d.%03d%s\r\n", ms / 60000, ms / 1000 % 60, ms % 1000, inf.loop[song] ? " LOOP" : "");
    fwrite(cap.dump.data(), 1, cap.dump.size(), o);
    fclose(o);
    printf("%s: %u frames, %zu bytes of registers\n", argv[2], frames, cap.dump.size());
    sp->stop();
    return 0;
}
