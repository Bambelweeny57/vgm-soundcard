// VGM player: runs the tune's YM2151 writes through ymfm and plays the result on the PCM5102.
// The DAC runs at the YM2151's own sample rate (clock / 64 = 62500 Hz at 4 MHz), so no resampling.
// One ymfm YM2151 is too slow for one core (about 117%), so two copies run, one per core, both fed every
// register write: core 1 makes channels 0-3 and core 0 channels 4-7. The halves are added and the
// YM3012 DAC rounding applied to the total, as on the real chip. SegaPCM (src/segapcm.h) runs on core 0
// with the second half, at half the YM2151's rate (clock / 128), and is mixed in with interpolation.
#include <cstdio>
#include <cmath>
#include <cassert>
#include <cstdlib>
#include <new>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "ymfm_opm.h"
#include "segapcm.h"
extern "C" {
#include "board.h"
}

#define FRAMES 256 // stereo samples per I2S write

static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

class opm_host : public ymfm::ymfm_interface
{
};

// A YM2151 that can make only some of its channels.
class opm_part : public ymfm::ym2151
{
public:
    using ym2151::ym2151;
    void generate_channels(output_data &out, uint32_t chanmask)
    {
        m_fm.clock(chanmask);
        m_fm.output(out.clear(), 0, 32767, chanmask);
    }
};

static i2s_chan_handle_t tx;
static uint32_t tx_rate;

static void i2s_start(uint32_t rate)
{
    if (tx && rate == tx_rate)
        return;
    if (tx) {
        i2s_channel_disable(tx);
        i2s_del_channel(tx);
    }
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = 6;
    chan.dma_frame_num = FRAMES;
    chan.auto_clear = true; // silence, not a repeating buffer, while the next tune loads
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &tx, NULL));
    i2s_std_config_t std = {};
    std.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    std.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    std.gpio_cfg.mclk = I2S_GPIO_UNUSED; // the PCM5102 makes its own clock (SCK tied to GND)
    std.gpio_cfg.bclk = (gpio_num_t)I2S_BCK;
    std.gpio_cfg.ws = (gpio_num_t)I2S_LCK;
    std.gpio_cfg.dout = (gpio_num_t)I2S_DIN;
    std.gpio_cfg.din = I2S_GPIO_UNUSED;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &std));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));
    tx_rate = rate;
}

static inline int16_t clamp16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }

// Low-pass filter, standing in for the analog filter after an arcade board's DAC. Second-order
// Butterworth (biquad), one per output channel. The BOOT button steps through the settings.
static const struct { int hz; const char *name; uint8_t r, g, b; } filters[] = {
    { 0, "off", 0, 40, 0 }, { 16000, "16 kHz", 30, 30, 0 }, { 10000, "10 kHz", 40, 12, 0 },
};
static int filter_sel = 1; // 16 kHz: the user preferred it on After Burner (2026-12-18)

// Level: quiet tunes are boosted up to MAX_GAIN, but the gain drops at once (for the rest of the tune)
// whenever a sample would go over TARGET. Raw peaks: Ken ~5000, After Burner (YM only) ~17000.
// Near full scale (2 V from the PCM5102) the user's sound bar distorted, so TARGET leaves headroom.
#define MAX_GAIN 4.0f
#define PCM_SCALE 1.3f // SegaPCM against the YM2151: 1.0 was a tiny bit quiet by ear (VGMPlay uses 1.5)
#define TARGET 20000.0f

struct biquad {
    float b0, b1, b2, a1, a2, z1[2], z2[2];
    void set(int hz, uint32_t rate)
    {
        z1[0] = z1[1] = z2[0] = z2[1] = 0;
        if (!hz) {
            b0 = 1, b1 = b2 = a1 = a2 = 0;
            return;
        }
        float w = 2 * (float)M_PI * hz / rate, c = cosf(w), al = sinf(w) / (2 * (float)M_SQRT1_2);
        float a0 = 1 + al;
        b0 = (1 - c) / 2 / a0, b1 = (1 - c) / a0, b2 = b0;
        a1 = -2 * c / a0, a2 = (1 - al) / a0;
    }
    float run(int ch, float x)
    {
        float y = b0 * x + z1[ch];
        z1[ch] = b1 * x - a1 * y + z2[ch];
        z2[ch] = b2 * x - a2 * y;
        return y;
    }
};

// The BOOT button (GPIO 0, low when pressed), checked once per buffer (about 4 ms):
// a short tap returns 1 (next filter) when released, holding it for a second returns 2 (next tune).
static int boot_button()
{
    static bool init, was, held;
    static int64_t down_at;
    if (!init) {
        gpio_config_t io = {};
        io.pin_bit_mask = 1ULL << 0;
        io.mode = GPIO_MODE_INPUT;
        io.pull_up_en = GPIO_PULLUP_ENABLE;
        gpio_config(&io);
        init = true;
    }
    bool down = !gpio_get_level(GPIO_NUM_0);
    int64_t now = esp_timer_get_time();
    int result = 0;
    if (down && !was) {
        down_at = now;
        held = false;
    } else if (down && !held && now - down_at > 1000000) {
        held = true;
        result = 2;
    } else if (!down && was && !held && now - down_at > 30000) {
        result = 1;
    }
    was = down;
    return result;
}

struct vgm_state {
    const uint8_t *vgm;
    size_t size;
    uint32_t p, loop_at, wait; // wait in VGM ticks (1/44100 s)
    int loops;
    bool ok;
};

// Runs commands until the next wait. Returns false at the end of the tune (or on an error).
// SegaPCM writes and ROM go to `pcm`, or are skipped if it is NULL.
static bool vgm_step(vgm_state &v, ymfm::ym2151 &opm, segapcm *pcm)
{
    const uint8_t *vgm = v.vgm;
    uint32_t &p = v.p;
    while (!v.wait) {
        if (p >= v.size)
            return false;
        uint8_t c = vgm[p];
        if (c == 0x54) { // YM2151 write
            opm.write_address(vgm[p + 1]);
            opm.write_data(vgm[p + 2]);
            p += 3;
        } else if (c == 0x61) {
            v.wait = vgm[p + 1] | vgm[p + 2] << 8;
            p += 3;
        } else if (c == 0x62) {
            v.wait = 735, p++;
        } else if (c == 0x63) {
            v.wait = 882, p++;
        } else if ((c & 0xf0) == 0x70) {
            v.wait = (c & 15) + 1, p++;
        } else if ((c & 0xf0) == 0x80) { // YM2612 PCM byte + wait: skipped
            v.wait = c & 15, p++;
        } else if (c == 0x66) { // end of data
            if (!v.loop_at || v.loops-- <= 0)
                return false;
            p = v.loop_at;
        } else if (c == 0x67) { // data block
            uint32_t len = u32(vgm + p + 3) & 0x7fffffff;
            if (pcm && vgm[p + 2] == 0x80 && !pcm->load_block(vgm + p + 7, len))
                printf("SegaPCM: no room for the sample ROM\n");
            p += 7 + len;
        } else if (c == 0xc0) { // SegaPCM write
            if (pcm)
                pcm->write(vgm[p + 1] | vgm[p + 2] << 8, vgm[p + 3]);
            p += 4;
        } else if (c >= 0x30 && c <= 0x3f) {
            p += 2;
        } else if ((c >= 0x40 && c <= 0x4e) || (c >= 0x50 && c <= 0x5f) || (c >= 0xa0 && c <= 0xbf)) {
            p += 3;
        } else if (c >= 0xc1 && c <= 0xdf) {
            p += 4;
        } else if (c >= 0xe0) {
            p += 5;
        } else {
            printf("Unknown VGM command %02x at %lx\n", c, (unsigned long)p);
            v.ok = false;
            return false;
        }
    }
    return true;
}

// One half of the player: its own YM2151 copy and its own read position in the tune.
struct half_player {
    opm_host host;
    opm_part opm{ host };
    vgm_state v;
    uint32_t rate, frac, chanmask;
    bool playing;
    int64_t busy;
    int32_t out[2 * FRAMES];
    segapcm *pcm;               // only on one half
    int32_t pcm_out[2 * FRAMES]; // SegaPCM, at the YM2151's rate
    int32_t pcm_prev[2], pcm_cur[2];

    void start(const uint8_t *vgm, size_t size, int loops, uint32_t mask, segapcm *pcm_chip)
    {
        pcm = pcm_chip;
        pcm_prev[0] = pcm_prev[1] = pcm_cur[0] = pcm_cur[1] = 0;
        if (pcm)
            pcm->reset(u32(vgm + 8) >= 0x151 ? u32(vgm + 0x3c) : 0);
        uint32_t ver = u32(vgm + 8);
        v = {};
        v.vgm = vgm;
        v.size = size;
        v.p = ver >= 0x150 && u32(vgm + 0x34) ? 0x34 + u32(vgm + 0x34) : 0x40;
        v.loop_at = u32(vgm + 0x1c) ? 0x1c + u32(vgm + 0x1c) : 0;
        v.loops = loops;
        v.ok = true;
        opm.reset();
        rate = opm.sample_rate(u32(vgm + 0x30) & 0x3fffffff);
        frac = 0;
        chanmask = mask;
        busy = 0;
        playing = vgm_step(v, opm, pcm);
    }

    void render()
    {
        int64_t t0 = esp_timer_get_time();
        for (int i = 0; i < FRAMES; i++) {
            ymfm::ym2151::output_data o;
            if (playing)
                opm.generate_channels(o, chanmask);
            else
                o.clear();
            out[2 * i] = o.data[0];
            out[2 * i + 1] = o.data[1];
            if (pcm) { // one SegaPCM sample per two YM2151 samples: interpolate between them
                if (!(i & 1)) {
                    pcm_prev[0] = pcm_cur[0], pcm_prev[1] = pcm_cur[1];
                    pcm_cur[0] = pcm_cur[1] = 0;
                    pcm->sample(pcm_cur[0], pcm_cur[1]);
                    pcm_out[2 * i] = pcm_prev[0];
                    pcm_out[2 * i + 1] = pcm_prev[1];
                } else {
                    pcm_out[2 * i] = (pcm_prev[0] + pcm_cur[0]) / 2;
                    pcm_out[2 * i + 1] = (pcm_prev[1] + pcm_cur[1]) / 2;
                }
            }
            // one output sample is 44100 / rate VGM ticks
            for (frac += 44100; playing && frac >= rate; frac -= rate) {
                v.wait--;
                playing = vgm_step(v, opm, pcm);
            }
        }
        busy += esp_timer_get_time() - t0;
    }
};

static half_player *halves[2];
static segapcm *pcm_chip;

// In internal RAM: malloc would put anything over 16 KB in the (slower) PSRAM.
static half_player *new_half()
{
    void *mem = heap_caps_malloc(sizeof(half_player), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    assert(mem);
    return new (mem) half_player;
}
static SemaphoreHandle_t go, done;

// Core 0: renders the second half whenever core 1 asks.
static void helper_task(void *arg)
{
    for (;;) {
        xSemaphoreTake(go, portMAX_DELAY);
        halves[1]->render();
        xSemaphoreGive(done);
    }
}

extern "C" bool vgm_play(const uint8_t *vgm, size_t size, int loops)
{
    uint32_t clock = u32(vgm + 0x30) & 0x3fffffff;
    if (!clock) {
        printf("No YM2151 in this file\n");
        return false;
    }
    if (!halves[0]) {
        halves[0] = new_half();
        halves[1] = new_half();
        pcm_chip = new segapcm;
        pcm_chip->alloc = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
        printf("Player halves %u bytes each\n", (unsigned)sizeof(half_player));
        go = xSemaphoreCreateBinary();
        done = xSemaphoreCreateBinary();
        xTaskCreatePinnedToCore(helper_task, "opm1", 4096, NULL, 10, NULL, 0);
    }
    half_player &a = *halves[0], &b = *halves[1];
    bool has_pcm = u32(vgm + 8) >= 0x151 && u32(vgm + 0x38);
    a.start(vgm, size, loops, 0x0f, NULL);                        // channels 0-3
    b.start(vgm, size, loops, 0xf0, has_pcm ? pcm_chip : NULL); // channels 4-7, and SegaPCM
    uint32_t rate = a.rate;
    i2s_start(rate);
    printf("YM2151 at %lu Hz, output %lu Hz, on both cores\n", (unsigned long)clock, (unsigned long)rate);

    static int16_t buf[2 * FRAMES];
    static biquad lp;
    lp.set(filters[filter_sel].hz, rate);
    led_set(filters[filter_sel].r, filters[filter_sel].g, filters[filter_sel].b);
    int64_t report = esp_timer_get_time();
    uint64_t frames = 0;
    uint32_t clipped = 0;
    int32_t peak = 0;
    float gain = MAX_GAIN;
    while (a.playing || b.playing) {
        xSemaphoreGive(go);
        a.render();
        xSemaphoreTake(done, portMAX_DELAY);
        for (int i = 0; i < FRAMES; i++) {
            ymfm::ym2151::output_data o;
            o.data[0] = a.out[2 * i] + b.out[2 * i];
            o.data[1] = a.out[2 * i + 1] + b.out[2 * i + 1];
            o.roundtrip_fp(); // the YM3012 DAC's 10.3 floating point
            for (int ch = 0; ch < 2; ch++) {
                float x = o.data[ch];
                if (has_pcm)
                    x += b.pcm_out[2 * i + ch] * PCM_SCALE;
                x = lp.run(ch, x);
                float ax = fabsf(x);
                if (ax * gain > TARGET)
                    gain = TARGET / ax;
                int32_t v = lrintf(x * gain), mag = v < 0 ? -v : v;
                if (mag > peak)
                    peak = mag;
                if (mag > 32767)
                    clipped++;
                buf[2 * i + ch] = clamp16(v);
            }
        }
        frames += FRAMES;
        size_t written;
        i2s_channel_write(tx, buf, sizeof buf, &written, portMAX_DELAY);
        int button = boot_button();
        if (button == 2) {
            printf("Skipping to the next tune\n");
            break;
        }
        if (button == 1) {
            filter_sel = (filter_sel + 1) % (sizeof filters / sizeof filters[0]);
            lp.set(filters[filter_sel].hz, rate);
            led_set(filters[filter_sel].r, filters[filter_sel].g, filters[filter_sel].b);
            printf("Filter %s\n", filters[filter_sel].name);
        }
        int64_t now = esp_timer_get_time();
        if (now - report >= 2000000) {
            // share of each core: time spent emulating / time the samples last
            unsigned secs = frames / rate;
            printf("Playing %u:%02u, core 1 %d%%, core 0 %d%%, peak %ld, clipped %lu, gain %.2f, filter %s\n",
                   secs / 60, secs % 60, (int)(a.busy * rate / 10000 / frames), (int)(b.busy * rate / 10000 / frames),
                   (long)peak, (unsigned long)clipped, gain, filters[filter_sel].name);
            peak = 0;
            clipped = 0;
            report = now;
        }
    }
    if (has_pcm)
        pcm_chip->reset(0); // frees the sample ROM
    return a.v.ok && b.v.ok;
}
