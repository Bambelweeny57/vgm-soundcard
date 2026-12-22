// VGM player: plays a tune through the engine (src/engine.h) on the PCM5102, at the FM chip's own
// sample rate (YM2151: clock / 64 = 62500 Hz at 4 MHz; YM2612: clock / 144 = 53267 Hz on the Mega Drive).
// One ymfm FM chip is too slow for one core (a YM2151 needs about 117%), so the tune is played by two
// engine parts, one per core, both fed every register write: core 1 makes the first half of the FM
// channels and core 0 the rest, plus the other chips (SegaPCM, SN76489, the YM2612's DAC).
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
#include "engine.h"
#include "sap.h"
extern "C" {
#include "board.h"
}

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
// whenever a sample would go over TARGET. Raw peaks: Ken ~5000, After Burner (YM only) ~17000,
// Sonic 1 Green Hill Zone ~22000.
// Near full scale (2 V from the PCM5102) the user's sound bar distorted, so TARGET leaves headroom.
#define MAX_GAIN 4.0f
#define TARGET 20000.0f

// The disco light: the RGB LED following the music, about 50 times a second. The output is split
// into bass (below ~150 Hz), middle and highs (above ~2.5 kHz); each band's level is taken against
// its own recent peak, so quiet and loud tunes both light it up. The bass sets the brightness and
// moves the colour on by a third at each beat; the middle adds to the brightness, the highs make
// the colour drift.
bool led_disco;

static struct disco {
    uint32_t rate;
    float a_lo, a_hi, lo, hi, sum[3], peak[3], env[3], beat_avg, hue;
    bool in_beat;
    int n;
    int64_t hold_until; // showing the filter's colour until then

    void begin(uint32_t r)
    {
        rate = r;
        a_lo = 1 - expf(-2 * (float)M_PI * 150 / rate);
        a_hi = 1 - expf(-2 * (float)M_PI * 2500 / rate);
        lo = hi = beat_avg = hue = 0;
        for (int b = 0; b < 3; b++)
            sum[b] = env[b] = 0, peak[b] = 1;
        in_beat = false;
        n = 0;
        hold_until = esp_timer_get_time() + 1000000;
    }
    void put(float m)
    {
        lo += (m - lo) * a_lo;
        hi += (m - hi) * a_hi;
        sum[0] += fabsf(lo);
        sum[1] += fabsf(hi - lo);
        sum[2] += fabsf(m - hi);
        n++;
    }
    void show()
    {
        if (n < (int)rate / 50)
            return;
        float x[3];
        for (int b = 0; b < 3; b++) {
            float level = sum[b] / n;
            sum[b] = 0;
            peak[b] = fmaxf(fmaxf(level, peak[b] * 0.995f), 30); // falls by half in ~3 s
            x[b] = level / peak[b];
            env[b] = fmaxf(x[b], env[b] * 0.8f);
        }
        n = 0;
        if (!in_beat && x[0] > 0.35f && x[0] > 1.4f * beat_avg) {
            in_beat = true;
            hue += 1.0f / 3;
        } else if (in_beat && x[0] < beat_avg)
            in_beat = false;
        beat_avg += (x[0] - beat_avg) * 0.05f;
        hue += 0.002f + 0.01f * env[2];
        hue -= floorf(hue);
        if (esp_timer_get_time() < hold_until)
            return;
        float v = 3 + 60 * fmaxf(env[0] * env[0], 0.6f * env[1] * env[1]);
        float h = hue * 6, f = h - floorf(h);
        float rgb[3];
        switch ((int)h % 6) {
        case 0: rgb[0] = 1, rgb[1] = f, rgb[2] = 0; break;
        case 1: rgb[0] = 1 - f, rgb[1] = 1, rgb[2] = 0; break;
        case 2: rgb[0] = 0, rgb[1] = 1, rgb[2] = f; break;
        case 3: rgb[0] = 0, rgb[1] = 1 - f, rgb[2] = 1; break;
        case 4: rgb[0] = f, rgb[1] = 0, rgb[2] = 1; break;
        default: rgb[0] = 1, rgb[1] = 0, rgb[2] = 1 - f; break;
        }
        led_set((uint8_t)(rgb[0] * v), (uint8_t)(rgb[1] * v), (uint8_t)(rgb[2] * v));
    }
} light;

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

// The output, shared by the VGM and SAP players: filter, automatic level, the DAC, the BOOT
// button and a status line every 2 s. put() the buffer's FRAMES samples, then send() it.
static struct output {
    uint32_t rate;
    biquad lp;
    int16_t buf[2 * FRAMES];
    int64_t report;
    uint64_t frames;
    uint32_t clipped;
    int32_t peak, buf_peak;
    float gain;

    void begin(uint32_t r)
    {
        rate = r;
        i2s_start(rate);
        lp.set(filters[filter_sel].hz, rate);
        led_set(filters[filter_sel].r, filters[filter_sel].g, filters[filter_sel].b);
        light.begin(rate);
        report = esp_timer_get_time();
        frames = 0;
        clipped = 0;
        peak = buf_peak = 0;
        gain = MAX_GAIN;
        vgm_played = 0;
    }
    void put(int i, const float x[2])
    {
        float mono = 0;
        for (int ch = 0; ch < 2; ch++) {
            float y = lp.run(ch, x[ch]);
            mono += y;
            float ay = fabsf(y);
            if (ay * gain > TARGET)
                gain = TARGET / ay;
            int32_t v = lrintf(y * gain * vgm_volume), mag = v < 0 ? -v : v;
            if (mag > peak)
                peak = mag;
            if (mag > buf_peak)
                buf_peak = mag;
            if (mag > 32767)
                clipped++;
            buf[2 * i + ch] = clamp16(v);
        }
        if (led_disco)
            light.put(mono * 0.5f);
    }
    void pick_filter(int sel)
    {
        filter_sel = sel;
        lp.set(filters[filter_sel].hz, rate);
        led_set(filters[filter_sel].r, filters[filter_sel].g, filters[filter_sel].b);
        light.hold_until = esp_timer_get_time() + 1000000;
        printf("Filter %s\n", filters[filter_sel].name);
    }
    // Returns false when playing should stop: vgm_stop, vgm_skip, or the button held for a second.
    bool send()
    {
        frames += FRAMES;
        vgm_played = frames / rate;
        vgm_level = buf_peak;
        buf_peak = 0;
        if (vgm_stop)
            return false;
        size_t written;
        i2s_channel_write(tx, buf, sizeof buf, &written, portMAX_DELAY);
        if (vgm_pause) { // silence until resumed (or stopped / skipped)
            static const int16_t quiet[2 * FRAMES] = {};
            vgm_level = 0;
            while (vgm_pause && !vgm_stop && !vgm_skip)
                i2s_channel_write(tx, quiet, sizeof quiet, &written, portMAX_DELAY);
        }
        if (vgm_skip) {
            vgm_skip = false;
            return false;
        }
        int button = boot_button();
        if (button == 2) {
            printf("Skipping to the next tune\n");
            return false;
        }
        if (button == 1)
            pick_filter((filter_sel + 1) % (sizeof filters / sizeof filters[0]));
        int want = vgm_filter_req;
        if (want >= 0 && want < (int)(sizeof filters / sizeof filters[0])) {
            vgm_filter_req = -1;
            if (want != filter_sel)
                pick_filter(want);
        }
        vgm_filter = filter_sel;
        if (led_disco)
            light.show();
        return true;
    }
    bool due()
    {
        int64_t now = esp_timer_get_time();
        if (now - report < 2000000)
            return false;
        report = now;
        return true;
    }
    void status(const char *load)
    {
        unsigned secs = frames / rate;
        printf("Playing %u:%02u, %s, peak %ld, clipped %lu, gain %.2f, filter %s\n", secs / 60, secs % 60, load,
               (long)peak, (unsigned long)clipped, gain, filters[filter_sel].name);
        peak = 0;
        clipped = 0;
    }
} out;

// One engine part with the time it spent rendering. In internal RAM: malloc would put anything
// over 16 KB in the (slower) PSRAM.
struct timed_part : vgm::part {
    int64_t busy;
    void timed_render()
    {
        int64_t t0 = esp_timer_get_time();
        render();
        busy += esp_timer_get_time() - t0;
    }
};

volatile bool vgm_stop;
volatile bool vgm_pause, vgm_skip;
volatile float vgm_volume = 1.0f;
volatile int vgm_filter_req = -1, vgm_filter = 1;
volatile int vgm_song, vgm_songs;
volatile uint32_t vgm_length;
volatile int32_t vgm_level;
volatile uint32_t vgm_played;
void (*vgm_started)(bool ok, const char *chips);

static timed_part *parts[2];
static SemaphoreHandle_t go, done;

static timed_part *new_part()
{
    void *mem = heap_caps_malloc(sizeof(timed_part), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    assert(mem);
    timed_part *p = new (mem) timed_part;
    p->alloc = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }; // sample ROMs
    return p;
}

// Core 0: renders the second part whenever core 1 asks.
static void helper_task(void *arg)
{
    for (;;) {
        xSemaphoreTake(go, portMAX_DELAY);
        parts[1]->timed_render();
        xSemaphoreGive(done);
    }
}

extern "C" bool vgm_play(const uint8_t *vgm, size_t size, int loops)
{
    if (!parts[0]) {
        parts[0] = new_part();
        parts[1] = new_part();
        printf("Engine parts %u bytes each\n", (unsigned)sizeof(timed_part));
        go = xSemaphoreCreateBinary();
        done = xSemaphoreCreateBinary();
        xTaskCreatePinnedToCore(helper_task, "part1", 4096, NULL, 10, NULL, 0);
    }
    timed_part &a = *parts[0], &b = *parts[1];
    if (!a.start(vgm, size, loops, 0, 2) || !b.start(vgm, size, loops, 1, 2)) {
        a.stop();
        b.stop();
        printf("Nothing this player can play in this file\n");
        if (vgm_started)
            vgm_started(false, "");
        return false;
    }
    a.busy = b.busy = 0;
    uint32_t rate = a.rate;
    char chips[80];
    printf("%s, output %lu Hz, on both cores\n", a.hd.chips(chips, sizeof chips), (unsigned long)rate);
    vgm_played = 0;
    if (vgm_started)
        vgm_started(true, chips);

    vgm::part *both[2] = { &a, &b };
    out.begin(rate);
    while (a.playing || b.playing) {
        xSemaphoreGive(go);
        a.timed_render();
        xSemaphoreTake(done, portMAX_DELAY);
        for (int i = 0; i < FRAMES; i++) {
            float x[2];
            vgm::mix(both, 2, i, x);
            out.put(i, x);
        }
        if (!out.send())
            break;
        if (out.due()) {
            // share of each core: time spent emulating / time the samples last
            char load[48];
            snprintf(load, sizeof load, "core 1 %d%%, core 0 %d%%", (int)(a.busy * rate / 10000 / out.frames),
                     (int)(b.busy * rate / 10000 / out.frames));
            out.status(load);
        }
    }
    bool ok = a.ok && b.ok;
    a.stop();
    b.stop();
    return ok;
}

// SAP player (Atari POKEY music, src/sap.h): plays every song in the file in turn, on core 1 only
// (it needs only a small part of it). Each song plays for its TIME (3 minutes if it has none),
// then fades out over FADE seconds if it loops; holding BOOT skips to the next song.
#define SAP_FADE 5.0f
#define SAP_NO_TIME 180.0f

extern "C" bool sap_play(const uint8_t *file, size_t size)
{
    static sap::player *sp;
    if (!sp) {
        void *mem = heap_caps_malloc(sizeof(sap::player), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        assert(mem);
        sp = new (mem) sap::player;
        sp->alloc = [](size_t n) { // its 64 KB of Atari memory: internal RAM if there is room
            void *m = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            printf("Atari memory in %s (largest internal block %u)\n", m ? "internal RAM" : "PSRAM",
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            return m ? m : heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
        };
    }
    if (!sp->load(file, size)) {
        printf("Can't play this SAP file: %s\n", sp->error);
        return false;
    }
    const sap::info &in = sp->inf;
    printf("\"%s\" by %s (%s): %d songs, %s POKEY%s, %s\n", in.name, in.author, in.date, in.songs,
           in.stereo ? "two" : "one", in.stereo ? "s (stereo)" : "", in.ntsc ? "NTSC" : "PAL");
    bool ok = true;
    for (int song = 0; song < in.songs && !vgm_stop; song++) {
        if (!sp->start(song)) {
            printf("Song %d: %s\n", song + 1, sp->error);
            ok = false;
            continue;
        }
        float secs = in.time[song] > 0 ? in.time[song] : SAP_NO_TIME;
        bool fade = in.loop[song] || in.time[song] <= 0;
        uint64_t end = (uint64_t)(secs * sp->rate), fade_end = end + (fade ? (uint64_t)(SAP_FADE * sp->rate) : 0);
        printf("Song %d of %d, %u:%02u%s, output %lu Hz\n", song + 1, in.songs, (unsigned)secs / 60,
               (unsigned)secs % 60, fade ? " then a fade" : "", (unsigned long)sp->rate);
        vgm_song = song + 1;
        vgm_songs = in.songs;
        vgm_length = (uint32_t)(secs + (fade ? SAP_FADE : 0));
        if (vgm_started)
            vgm_started(true, in.stereo ? "2 POKEYs (stereo)" : "POKEY");
        out.begin(sp->rate);
        int64_t busy = 0;
        uint64_t done = 0;
        while (done < fade_end && sp->ok) {
            int64_t t0 = esp_timer_get_time();
            sp->render();
            busy += esp_timer_get_time() - t0;
            for (int i = 0; i < FRAMES; i++, done++) {
                float k = done < end ? 1.0f : done < fade_end ? (float)(fade_end - done) / (fade_end - end) : 0.0f;
                float x[2] = { sp->out[2 * i] * k, sp->out[2 * i + 1] * k };
                out.put(i, x);
            }
            if (!out.send())
                break;
            if (out.due()) {
                char load[32];
                snprintf(load, sizeof load, "core 1 %d%%", (int)(busy * sp->rate / 10000 / out.frames));
                out.status(load);
            }
        }
        if (!sp->ok) {
            printf("Song %d stopped: %s\n", song + 1, sp->error);
            ok = false;
        }
    }
    sp->stop();
    return ok;
}
