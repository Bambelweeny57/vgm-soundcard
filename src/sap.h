// SAP player: Atari 8-bit music (Slight Atari Player files, the ASMA collection). A SAP file holds
// the tune's own 6502 player and music; we run it on an emulated 6502 with the Atari's memory map
// and feed its register writes to one POKEY, or two for stereo (the second at 0xD210: left and
// right). Shared by the firmware (src/vgmplay.cpp) and the PC renderer (tools/pc/saprender.cpp);
// it doesn't depend on the ESP32.
//
// Types played:
//   B  INIT called with the song in A and returns; PLAYER called once a frame
//   C  the CMC player: PLAYER + 3 to start, PLAYER + 6 once a frame
//   D  INIT called with the song in A is the main program (often a sample player) and need not
//      return; PLAYER, if given, interrupts it once a frame (registers saved, as a VBI would)
//   S  as D, but no PLAYER: once a frame the byte at 0x45 counts down (and 0xB07B counts up when
//      it reaches 0), as the ASAP player does it
//   R  no 6502 code: a dump of the POKEY registers 0xD200-0xD208 (AUDF1, AUDC1 ... AUDF4, AUDC4,
//      AUDCTL), 9 bytes written every FASTPLAY lines; 18 with STEREO (left, then right; the spec
//      doesn't say, so our guess). Played once (ends silent); its length is the TIME if no TIME.
// Also the GTIA console speaker (CONSOL bit 3, 1-bit sound, both sides) and COVOX (tag COVOX
// D600: four 8-bit DACs at 0xD600-0xD603, 0 and 3 left, 1 and 2 right).
// POKEY timer interrupts (IRQEN) reach the 6502 through the vector at 0xFFFE. ANTIC's memory
// refresh takes 9 cycles of every scan line (114), as on the Atari with the screen off, so
// players that time their samples by counting cycles run at the right speed.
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
    bool covox;                 // COVOX at 0xD600
    int fastplay;               // scan lines between PLAYER calls (312 = once a PAL frame; S: 78)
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
    // Called (if set) for each write to POKEY registers 0-8 at its machine cycle (chip 1: the right
    // POKEY). For tools/pc/sap2r.cpp.
    void (*pokey_write)(void *ctx, uint32_t cycle, int chip, int reg, uint8_t v) = nullptr;
    void *pokey_ctx = nullptr;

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
    uint32_t linepos; // cycle % 114, kept alongside cycle
    void jump(uint32_t t)
    {
        cycle = t;
        linepos = t % 114;
    }
    uint32_t routine_start;
    bool in_routine = false, untimed = false;
    bool in_vbi = false; // D: PLAYER interrupting the main program
    int sides;   // POKEYs making sound: 2 for stereo, or for COVOX (a mono tune's POKEY then fed to both)
    uint8_t covox[4];
    bool speaker; // CONSOL bit 3
    void update_extra();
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
    void advance(int c); // c CPU cycles on, skipping ANTIC's refresh cycles
    void render_calls(uint32_t target); // B, C: PLAYER called once a frame
    void render_main(uint32_t target);  // D, S: the main program runs all the time
    void render_regs(uint32_t target);  // R: the dump's registers once a frame
    uint32_t r_frames, r_frame; // R: frames in the dump, the next one
    int r_bytes;                // R: bytes a frame (9, or 18 for stereo)
    void interrupt(uint16_t to, bool save_regs);
    void adc(uint8_t m);
    void sbc(uint8_t m);
    void push(uint8_t v) { ram[0x100 | s--] = v; }
    uint8_t pull() { return ram[0x100 | ++s]; }
};

} // namespace sap
