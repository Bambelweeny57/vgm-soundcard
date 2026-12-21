// Batch check for the SAP player (build: see tools/pc/README.md).
//   sapcheck list.txt [seconds]
// Renders the first song of every SAP file named in list.txt (one path a line) for some seconds
// (default 10) in one process, and prints one line per file:
//   path | ok / silent / stopped: why / can't play: why | peak | times faster than real time
// then a summary. For checking the player against a whole collection (e.g. ASMA).
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "../../src/sap.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: sapcheck list.txt [seconds]\n");
        return 1;
    }
    FILE *list = fopen(argv[1], "r");
    if (!list)
        return printf("can't open %s\n", argv[1]), 1;
    double secs = argc > 2 ? atof(argv[2]) : 10;
    auto *sp = new sap::player;
    int n = 0, ok = 0, silent = 0, stopped = 0, unplayable = 0;
    char line[1024];
    while (fgets(line, sizeof line, list)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!*line)
            continue;
        n++;
        FILE *f = fopen(line, "rb");
        std::vector<uint8_t> file;
        if (f) {
            for (int c; (c = fgetc(f)) != EOF;)
                file.push_back((uint8_t)c);
            fclose(f);
        }
        if (!sp->load(file.data(), file.size()) || !sp->start(0)) {
            printf("%s | can't play: %s\n", line, sp->error);
            unplayable++;
            continue;
        }
        uint32_t want = (uint32_t)(secs * sp->rate), done = 0;
        float peak = 0;
        auto t0 = std::chrono::steady_clock::now();
        while (done < want && sp->ok) {
            sp->render();
            for (int i = 0; i < 2 * FRAMES; i++)
                peak = fabsf(sp->out[i]) > peak ? fabsf(sp->out[i]) : peak;
            done += FRAMES;
        }
        double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        double speed = done / (double)sp->rate / (took > 0 ? took : 1e-9);
        if (!sp->ok) {
            printf("%s | stopped after %.2f s: %s | %.0f | %.0fx\n", line, done / (double)sp->rate, sp->error, peak, speed);
            stopped++;
        } else if (peak < 300) {
            printf("%s | silent | %.0f | %.0fx\n", line, peak, speed);
            silent++;
        } else {
            printf("%s | ok | %.0f | %.0fx\n", line, peak, speed);
            ok++;
        }
        sp->stop();
        fflush(stdout);
    }
    fclose(list);
    printf("%d files: %d ok, %d silent, %d stopped, %d can't play\n", n, ok, silent, stopped, unplayable);
    return 0;
}
