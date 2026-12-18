// Board test: blink the RGB LED (WS2812 on GPIO 48), report the hardware over serial and play a
// 440 Hz test tone through the PCM5102 DAC: left, right, then both, 2 seconds each.
#include <math.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "driver/rmt_tx.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"

#define LED_GPIO 48
#define I2S_BCK 4  // DAC BCK
#define I2S_LCK 5  // DAC LCK / LRCK
#define I2S_DIN 6  // DAC DIN

#define RATE 44100
#define TONE_HZ 440
#define LEVEL 6000 // of 32767: about -15 dB, keep the volume down at first

static rmt_channel_handle_t led_chan;
static rmt_encoder_handle_t led_enc;

static void led_init(void)
{
    rmt_tx_channel_config_t cfg = {
        .gpio_num = LED_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000, // 0.1 us per tick
        .mem_block_symbols = 64,
        .trans_queue_depth = 4,
    };
    ESP_ERROR_CHECK(rmt_new_tx_channel(&cfg, &led_chan));
    rmt_bytes_encoder_config_t enc = {
        .bit0 = { .level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9 },
        .bit1 = { .level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3 },
        .flags.msb_first = 1,
    };
    ESP_ERROR_CHECK(rmt_new_bytes_encoder(&enc, &led_enc));
    ESP_ERROR_CHECK(rmt_enable(led_chan));
}

static void led_set(uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t grb[3] = { g, r, b };
    rmt_transmit_config_t tx = { .loop_count = 0 };
    ESP_ERROR_CHECK(rmt_transmit(led_chan, led_enc, grb, sizeof grb, &tx));
    ESP_ERROR_CHECK(rmt_tx_wait_all_done(led_chan, 100));
}

static void tone_task(void *arg)
{
    static const char *side[] = { "left", "right", "both" };
    i2s_chan_handle_t tx;
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &tx, NULL));
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED, // the PCM5102 makes its own clock (SCK tied to GND)
            .bclk = I2S_BCK,
            .ws = I2S_LCK,
            .dout = I2S_DIN,
            .din = I2S_GPIO_UNUSED,
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &std));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));

    static int16_t buf[2 * 256];
    double phase = 0, step = 2 * M_PI * TONE_HZ / RATE;
    for (unsigned n = 0, mode = 0;; n += 256) {
        if (n >= 2 * RATE) {
            n = 0;
            mode = (mode + 1) % 3;
        }
        if (n == 0)
            printf("Tone %s\n", side[mode]);
        for (int i = 0; i < 256; i++) {
            int16_t v = (int16_t)(LEVEL * sin(phase));
            phase += step;
            if (phase > 2 * M_PI)
                phase -= 2 * M_PI;
            buf[2 * i] = mode != 1 ? v : 0;     // left
            buf[2 * i + 1] = mode != 0 ? v : 0; // right
        }
        size_t done;
        ESP_ERROR_CHECK(i2s_channel_write(tx, buf, sizeof buf, &done, portMAX_DELAY));
    }
}

void app_main(void)
{
    static const struct { const char *name; uint8_t r, g, b; } col[] = {
        { "red", 40, 0, 0 }, { "green", 0, 40, 0 }, { "blue", 0, 0, 40 }, { "off", 0, 0, 0 },
    };
    esp_chip_info_t chip;
    uint32_t flash = 0;

    led_init();
    esp_chip_info(&chip);
    esp_flash_get_size(NULL, &flash);
    printf("VGM sound card board test: %d cores, rev %d, flash %lu MB, PSRAM %u KB\n",
           chip.cores, chip.revision, (unsigned long)(flash >> 20),
           (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) >> 10));
    xTaskCreatePinnedToCore(tone_task, "tone", 4096, NULL, 5, NULL, 1);
    for (unsigned n = 0;; n++) {
        led_set(col[n % 4].r, col[n % 4].g, col[n % 4].b);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
