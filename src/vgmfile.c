// Loading .vgm and .vgz (gzipped .vgm) files, and other files as they are, into PSRAM.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "miniz.h"
#include "board.h"

uint8_t *file_load(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = n > 0 ? heap_caps_malloc(n, MALLOC_CAP_SPIRAM) : NULL;
    if (buf && fread(buf, 1, n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *size = n;
    return buf;
}

// Unpacks a gzip file (RFC 1952). Returns NULL if it isn't one or is damaged.
static uint8_t *gunzip(const uint8_t *in, size_t len, size_t *size)
{
    if (len < 18 || in[0] != 0x1f || in[1] != 0x8b || in[2] != 8)
        return NULL;
    uint8_t flags = in[3];
    size_t p = 10;
    if (flags & 4) // FEXTRA
        p += 2 + (in[p] | in[p + 1] << 8);
    if (flags & 8) // FNAME
        while (p < len && in[p++])
            ;
    if (flags & 16) // FCOMMENT
        while (p < len && in[p++])
            ;
    if (flags & 2) // FHCRC
        p += 2;
    if (p >= len - 8)
        return NULL;
    size_t out_len = in[len - 4] | in[len - 3] << 8 | in[len - 2] << 16 | (size_t)in[len - 1] << 24;
    uint8_t *out = heap_caps_malloc(out_len, MALLOC_CAP_SPIRAM);
    if (!out)
        return NULL;
    // The decompressor's state is about 11 KB: too big for a task stack, so it goes on the heap.
    tinfl_decompressor *d = malloc(sizeof *d);
    size_t in_len = len - 8 - p, got = out_len;
    tinfl_status st = TINFL_STATUS_FAILED;
    if (d) {
        tinfl_init(d);
        st = tinfl_decompress(d, in + p, &in_len, out, out, &got, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        free(d);
    }
    if (st != TINFL_STATUS_DONE || got != out_len) {
        free(out);
        return NULL;
    }
    *size = out_len;
    return out;
}

uint8_t *vgm_load(const char *path, size_t *size)
{
    size_t len;
    uint8_t *raw = file_load(path, &len);
    if (!raw)
        return NULL;
    if (len >= 4 && memcmp(raw, "Vgm ", 4) == 0) {
        *size = len;
        return raw;
    }
    uint8_t *vgm = gunzip(raw, len, size);
    free(raw);
    if (vgm && (*size < 0x40 || memcmp(vgm, "Vgm ", 4) != 0)) {
        free(vgm);
        vgm = NULL;
    }
    return vgm;
}
