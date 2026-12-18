// WS2812 RGB LED on GPIO 48, driven by the RMT peripheral.
#include "driver/rmt_tx.h"
#include "board.h"

static rmt_channel_handle_t led_chan;
static rmt_encoder_handle_t led_enc;

void led_init(void)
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

void led_set(uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t grb[3] = { g, r, b };
    rmt_transmit_config_t tx = { .loop_count = 0 };
    ESP_ERROR_CHECK(rmt_transmit(led_chan, led_enc, grb, sizeof grb, &tx));
    ESP_ERROR_CHECK(rmt_tx_wait_all_done(led_chan, 100));
}
