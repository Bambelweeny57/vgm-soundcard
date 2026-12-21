// SAP player: Atari 8-bit music (Slight Atari Player files, the ASMA collection). A SAP file holds
// the tune's own 6502 player and music; we run it on an emulated 6502 with the Atari's memory map
// and feed its register writes to one POKEY, or two for stereo (the second at 0xD210: left and
// right). Shared by the firmware (src/vgmplay.cpp) and the PC renderer (tools/pc/saprender.cpp);
// it doesn't depend on the ESP32.
//
// Types played: B (INIT called with the song in A, PLAYER once a frame) and C (CMC player:
// PLAYER + 3 to start, PLAYER + 6 once a frame). Not yet: D, S (digital players with their own
// main loop) and R (register dumps).
//
// Output at the machine clock / 32: 55420 Hz on PAL (1773447 Hz), 55930 Hz on NTSC (1789772 Hz).
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include "pokey.h"

#ifndef FRAMES
#define FRAMES 256 // samples rendered per call (the same as the VGM engine's)
#endif
#ifndef POKEY_SCALE
#define POKEY_SCALE 400.0f // one volume step: all four channels at 15 swing +-12000 once the DC is removed
#endif

namespace sap {

#define SAP_MAX_SONGS 32

struct info {
    char author[64], name[64], date[32];
    int songs, defsong;
    bool stereo, ntsc;
    char type;
    uint16_t init, player, music;
    bool has_music;
    int fastplay;               // scan lines between PLAYER calls (312 = once a PAL frame)
    float time[SAP_MAX_SONGS];  // seconds, 0 if not given
    bool loop[SAP_MAX_SONGS];   // the song repeats after its time
};

class player {
public:
    info inf;
    uint32_t clock, rate;
    float out[2 * FRAMES]; // left, right
    bool ok;                // false after the 6502 hit something it can't run
    char error[64];
    void *(*alloc)(size_t) = malloc; // for the 64 KB of Atari memory

    // Reads the file's header and checks its binary part. Returns false (and sets error) if it
    // isn't a SAP file this player can play.
    bool load(const uint8_t *file, size_t size);
    // Starts song (0-based): loads the binary into fresh memory and runs the song's init.
    bool start(int song);
    void render(); // FRAMES samples into out
    void stop();   // frees the memory

private:
    const uint8_t *file = nullptr, *bin = nullptr;
    size_t size = 0;
    uint8_t *ram = nullptr;
    pokey chip[2];
    uint32_t cycle, rendered, frame_cycles, next_frame, lines;
    uint32_t routine_start;
    bool in_routine, untimed;
    float dc_in[2], dc_out[2];
    // 6502
    uint8_t a, x, y, s, p;
    uint16_t pc;
    uint32_t op_cycle; // when the instruction being run started (the time of its register writes)

    uint8_t rd(uint16_t addr);
    void wr(uint16_t addr, uint8_t v);
    void call(uint16_t addr, uint8_t a_, uint8_t x_, uint8_t y_);
    bool run_untimed(uint32_t max_cycles);
    int step(); // one instruction; returns its cycles (0: can't run it)
    void adc(uint8_t m);
    void sbc(uint8_t m);
    void push(uint8_t v) { ram[0x100 | s--] = v; }
    uint8_t pull() { return ram[0x100 | ++s]; }
};

} // namespace sap
