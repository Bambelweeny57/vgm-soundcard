// PC check for the sound card's SAP player (build: see tools/pc/README.md).
//   saprender in.sap out.wav [song] [seconds]
// Plays one song (0-based, default 0) of an Atari SAP file through src/sap.cpp, as the firmware
// does, and writes it as a 16-bit stereo WAV at the player's rate (no filter and no automatic
// level). Prints the file's tags, the peak level and how much faster than real time it ran.
// Seconds defaults to the song's TIME, or 60.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../../src/sap.h"

// Each noise generator must come back to its first state after exactly its length, not before.
static bool check_lfsr(int bits, int tap)
{
    uint32_t start = (1u << bits) - 1, s = start, n = 0;
    do {
        uint32_t fb = (s ^ s >> tap) & 1;
        s = s >> 1 | fb << (bits - 1);
        n++;
    } while (s != start && n <= (1u << bits));
    return n == (1u << bits) - 1;
}

static void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void put16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: saprender in.sap out.wav [song] [seconds]\n");
        return 1;
    }
    if (!check_lfsr(4, 1) || !check_lfsr(5, 2) || !check_lfsr(9, 5) || !check_lfsr(17, 12))
        return printf("a noise generator isn't of maximal length\n"), 1;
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
        return printf("%s: %s\n", argv[1], sp->error), 1;
    const sap::info &in = sp->inf;
    printf("\"%s\" by %s (%s), type %c, %d songs, %s, %s, player called every %d lines\n", in.name,
           in.author, in.date, in.type, in.songs, in.stereo ? "stereo" : "mono", in.ntsc ? "NTSC" : "PAL",
           in.fastplay);
    if (song < 0 || song >= in.songs)
        return printf("no song %d\n", song), 1;
    double secs = argc > 4 ? atof(argv[4]) : in.time[song] > 0 ? in.time[song] : 60;
    if (!sp->start(song))
        return printf("song %d: %s\n", song, sp->error), 1;
    uint32_t rate = sp->rate, n = (uint32_t)(secs * rate);
    printf("song %d, %.2f s%s, at %u Hz\n", song, secs, in.loop[song] ? " (loops)" : "", rate);

    std::vector<int16_t> wav;
    float peak[2] = { 0, 0 };
    auto t0 = std::chrono::steady_clock::now();
    while (wav.size() < 2 * (size_t)n && sp->ok) {
        sp->render();
        for (int i = 0; i < 2 * FRAMES && wav.size() < 2 * (size_t)n; i++) {
            float v = sp->out[i];
            if (fabsf(v) > peak[i & 1])
                peak[i & 1] = fabsf(v);
            long l = lrintf(v);
            wav.push_back((int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l));
        }
    }
    double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!sp->ok)
        printf("stopped after %.2f s: %s\n", wav.size() / 2.0 / rate, sp->error);
    printf("peak left %.0f, right %.0f; %.0fx real time\n", peak[0], peak[1], wav.size() / 2.0 / rate / took);

    FILE *o = fopen(argv[2], "wb");
    if (!o)
        return printf("can't write %s\n", argv[2]), 1;
    uint32_t bytes = (uint32_t)(wav.size() * 2);
    fwrite("RIFF", 1, 4, o);
    put32(o, 36 + bytes);
    fwrite("WAVEfmt ", 1, 8, o);
    put32(o, 16);
    put16(o, 1);
    put16(o, 2);
    put32(o, rate);
    put32(o, rate * 4);
    put16(o, 4);
    put16(o, 16);
    fwrite("data", 1, 4, o);
    put32(o, bytes);
    fwrite(wav.data(), 2, wav.size(), o);
    fclose(o);
    sp->stop();
    return 0;
}
