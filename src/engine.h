// The VGM engine, shared by the firmware (src/vgmplay.cpp) and the PC renderer (tools/pc/vgmrender.cpp).
// It doesn't depend on the ESP32.
//
// A tune is played by one or more parts. Each part reads the whole command stream with its own
// copy of the FM chip but makes only some of its channels, so the parts can run on different cores:
// on the ESP32 one ymfm YM2151 needs more than a whole core. The last part also makes the other
// chips (SN76489, SegaPCM, the YM2612's DAC channel goes with its channel 6). mix() adds the parts'
// outputs up and applies what the real chip does to the total (the YM2151's YM3012 DAC rounding,
// the YM2612's scaling), so one part and two parts give exactly the same samples.
//
// The output runs at the FM chip's own rate (YM2151: clock / 64, YM2612: clock / 144), or at 44100 Hz
// if there is no FM chip. The other chips are brought to that rate.
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include "ymfm_opm.h"
#include "ymfm_opn.h"
#include "segapcm.h"
#include "sn76489.h"

#define FRAMES 256 // samples rendered per call

// Levels of the other chips against the FM chip
#ifndef PCM_SCALE
#define PCM_SCALE 1.3f // SegaPCM against the YM2151: 1.0 was a tiny bit quiet by ear (VGMPlay uses 1.5)
#endif
#ifndef PSG_SCALE
#define PSG_SCALE 0.5f // SN76489: my square waves swing +-4096 per channel, the real chip 0 to full, so
                       // half (as in MAME's Mega Drive); 1.0 drowned the drums in Sonic (user, 2026-12-19)
#endif

namespace vgm {

inline uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// What a VGM header says (clocks are 0 for chips that aren't used).
struct header {
    uint32_t version, data_at, loop_at;
    uint32_t sn76489, ym2612, ym2151, segapcm, segapcm_intf, ym2203, ym2610;
    uint16_t sn_feedback;
    uint8_t sn_width;
    bool read(const uint8_t *vgm, size_t size);
    const char *chips(char *text, size_t len) const; // e.g. "YM2612 + SN76489"
};

enum fm_kind { FM_NONE, FM_OPM, FM_OPN2 };

class host : public ymfm::ymfm_interface
{
};

// A YM2151 that can make only some of its channels. The output is before the YM3012 DAC rounding.
class opm_part : public ymfm::ym2151
{
public:
    using ym2151::ym2151;
    void generate_channels(int32_t *out, uint32_t chanmask);
};

// A YM2612 that can make only some of its channels (bit 5 includes the DAC). The output is the
// raw channel sum, before the chip's scaling.
class opn2_part : public ymfm::ym2612
{
public:
    using ym2612::ym2612;
    void generate_channels(int32_t *out, uint32_t chanmask);
};

struct part {
    host h;
    opm_part opm{ h };
    opn2_part opn2{ h };
    sn76489 psg;
    segapcm pcm;
    void *(*alloc)(size_t) = malloc; // for the sample ROMs (the firmware puts them in PSRAM)

    header hd;
    fm_kind fm;
    uint32_t rate;     // output samples per second
    uint32_t fm_mask;  // the FM channels this part makes
    bool extras;       // this part makes the other chips
    bool playing, ok;  // ok: false after an error in the file
    int index, count;

    int32_t fm_out[2 * FRAMES]; // raw FM channel sums, left and right
    float extra[2 * FRAMES];    // the other chips, already scaled

    // index of count parts. Returns false if the tune has nothing this engine can play.
    bool start(const uint8_t *vgm, size_t size, int loops, int index, int count);
    void render(); // FRAMES samples into fm_out / extra
    void stop();   // frees the sample ROMs

private:
    const uint8_t *vgm;
    size_t size;
    uint32_t p, wait, frac;
    int loops;
    const uint8_t *bank; // YM2612 PCM data (data blocks of type 0)
    uint8_t *bank_copy;  // when there is more than one block they are copied together here
    uint32_t bank_size, bank_pos;
    uint32_t pcm_step, pcm_pos; // SegaPCM: its samples per output sample, 16.16
    int32_t pcm_prev[2], pcm_cur[2];
    bool step();
    void data_block();
};

// Adds up sample i of the parts into left and right.
void mix(part *const *parts, int count, int i, float out[2]);

} // namespace vgm
