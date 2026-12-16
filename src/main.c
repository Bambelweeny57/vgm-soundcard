// First board test: blink the RGB LED (WS2812 on GPIO 48) and report the hardware over serial.
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/rmt_tx.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"

#define LED_GPIO 48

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
    for (unsigned n = 0;; n++) {
        if (n % 4 == 0)
            printf("VGM sound card board test: %d cores, rev %d, flash %lu MB, PSRAM %u KB\n",
                   chip.cores, chip.revision, (unsigned long)(flash >> 20),
                   (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) >> 10));
        led_set(col[n % 4].r, col[n % 4].g, col[n % 4].b);
        printf("LED %s\n", col[n % 4].name);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
