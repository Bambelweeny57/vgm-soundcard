// 440 Hz test tone through the PCM5102 DAC: left, right, then both, 2 seconds each.
#include <math.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "board.h"

#define RATE 44100
#define TONE_HZ 440
#define LEVEL 6000 // of 32767: about -15 dB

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

void tone_start(void)
{
    xTaskCreatePinnedToCore(tone_task, "tone", 4096, NULL, 5, NULL, 1);
}
