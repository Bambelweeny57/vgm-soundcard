// The touch screen player's display and touch panel, and LVGL on top of them (Waveshare
// ESP32-S3-Touch-LCD-2.8): ST7789T3 on SPI (240 x 320, portrait, USB socket at the bottom),
// CST328 touch on I2C, backlight by PWM. LVGL is only ever called from the UI task (ui.c).
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "board.h"
#include "touch28.h"

#define LCD_W 240
#define LCD_H 320
#define LCD_HOST SPI3_HOST
#define BUF_LINES 40 // LVGL draws in bands of this many lines, two buffers (DMA from one while drawing the other)

#define TOUCH_PORT I2C_NUM_0
#define TOUCH_ADDR 0x1A
#define TOUCH_COUNT_REG 0xD005 // low 4 bits: points touched; written back as 0 once read
#define TOUCH_XY_REG 0xD000

static esp_lcd_panel_handle_t panel;
static esp_lcd_panel_io_handle_t lcd_io;
static lv_disp_drv_t disp_drv;
static lv_disp_draw_buf_t draw_buf;
static lv_indev_drv_t touch_drv;

static bool flush_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx)
{
    lv_disp_flush_ready((lv_disp_drv_t *)ctx);
    return false;
}

static uint16_t *shadow; // a copy of the whole screen (PSRAM), for screenshots

static void flush(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *pixels)
{
    if (shadow) {
        int w = a->x2 - a->x1 + 1;
        for (int y = a->y1; y <= a->y2; y++)
            memcpy(shadow + y * LCD_W + a->x1, (uint16_t *)pixels + (y - a->y1) * w, w * 2);
    }
    esp_lcd_panel_draw_bitmap(panel, a->x1, a->y1, a->x2 + 1, a->y2 + 1, pixels);
}

// The screen as last drawn, on the console: a "SCREENSHOT w h" line, the RGB565 pixels
// (little-endian, row by row) in base64 lines, then "END". boards/touch28/screenshot.py makes a PNG of it.
void display_screenshot(void)
{
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!shadow)
        return;
    const uint8_t *p = (const uint8_t *)shadow;
    size_t n = LCD_W * LCD_H * 2;
    printf("\nSCREENSHOT %d %d\n", LCD_W, LCD_H);
    char line[241];
    int k = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        line[k++] = b64[v >> 18 & 63];
        line[k++] = b64[v >> 12 & 63];
        line[k++] = i + 1 < n ? b64[v >> 6 & 63] : '=';
        line[k++] = i + 2 < n ? b64[v & 63] : '=';
        if (k == 240 || i + 3 >= n) {
            line[k] = 0;
            puts(line);
            fflush(stdout);
            k = 0;
            vTaskDelay(1); // the console has no driver here: it drops what the PC hasn't taken yet
        }
    }
    printf("END\n");
    fflush(stdout);
}

static void lcd_init(void)
{
    spi_bus_config_t bus = {
        .sclk_io_num = LCD_SCLK,
        .mosi_io_num = LCD_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_W * BUF_LINES * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO));
    esp_lcd_panel_io_spi_config_t io = {
        .dc_gpio_num = LCD_DC,
        .cs_gpio_num = LCD_CS,
        .pclk_hz = 80 * 1000 * 1000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
        .on_color_trans_done = flush_done,
        .user_ctx = &disp_drv,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io, &lcd_io));
    esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(lcd_io, &dev, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    // The ST7789T3's own settings, as Waveshare's demo sends them. 0xB0 0x00 0xE8: pixels
    // little-endian, as LVGL keeps them in memory.
    static const struct { uint8_t cmd, len, data[14]; } setup[] = {
        { 0xB0, 2, { 0x00, 0xE8 } },
        { 0xB2, 5, { 0x0C, 0x0C, 0x00, 0x33, 0x33 } },
        { 0xB7, 1, { 0x75 } },
        { 0xBB, 1, { 0x1A } },
        { 0xC0, 1, { 0x80 } },
        { 0xC2, 2, { 0x01, 0xFF } },
        { 0xC3, 1, { 0x13 } },
        { 0xC4, 1, { 0x20 } },
        { 0xC6, 1, { 0x0F } },
        { 0xD0, 1, { 0xA4 } },
        { 0xE0, 14, { 0xD0, 0x0D, 0x14, 0x0D, 0x0D, 0x09, 0x38, 0x44, 0x4E, 0x3A, 0x17, 0x18, 0x2F, 0x30 } },
        { 0xE1, 14, { 0xD0, 0x09, 0x0F, 0x08, 0x07, 0x14, 0x37, 0x44, 0x4D, 0x38, 0x15, 0x16, 0x2C, 0x2E } },
    };
    for (int i = 0; i < sizeof setup / sizeof setup[0]; i++)
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(lcd_io, setup[i].cmd, setup[i].data, setup[i].len));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, true, false)); // portrait, USB socket at the bottom
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
}

void display_backlight(int percent)
{
    static bool init;
    if (!init) {
        ledc_timer_config_t timer = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .duty_resolution = LEDC_TIMER_10_BIT,
            .timer_num = LEDC_TIMER_0,
            .freq_hz = 5000,
            .clk_cfg = LEDC_AUTO_CLK,
        };
        ESP_ERROR_CHECK(ledc_timer_config(&timer));
        ledc_channel_config_t ch = {
            .gpio_num = LCD_BACKLIGHT,
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = LEDC_CHANNEL_0,
            .timer_sel = LEDC_TIMER_0,
            .duty = 0,
        };
        ESP_ERROR_CHECK(ledc_channel_config(&ch));
        init = true;
    }
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1023 * percent / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static esp_err_t touch_read(uint16_t reg, uint8_t *data, size_t len)
{
    uint8_t addr[2] = { reg >> 8, reg & 0xff };
    return i2c_master_write_read_device(TOUCH_PORT, TOUCH_ADDR, addr, 2, data, len, pdMS_TO_TICKS(20));
}

static esp_err_t touch_write(uint16_t reg, uint8_t v)
{
    uint8_t msg[3] = { reg >> 8, reg & 0xff, v };
    return i2c_master_write_to_device(TOUCH_PORT, TOUCH_ADDR, msg, 3, pdMS_TO_TICKS(20));
}

static void touch_init(void)
{
    i2c_config_t cfg = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = TOUCH_SDA,
        .scl_io_num = TOUCH_SCL,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = 400000,
    };
    ESP_ERROR_CHECK(i2c_param_config(TOUCH_PORT, &cfg));
    ESP_ERROR_CHECK(i2c_driver_install(TOUCH_PORT, I2C_MODE_MASTER, 0, 0, 0));
    gpio_config_t rst = { .pin_bit_mask = 1ULL << TOUCH_RST, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&rst);
    gpio_set_level(TOUCH_RST, 0); // reset is active low
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(100)); // its firmware starts up
    gpio_config_t irq = { .pin_bit_mask = 1ULL << TOUCH_INT, .mode = GPIO_MODE_INPUT };
    gpio_config(&irq);
    uint8_t n;
    printf("Touch controller %s\n", touch_read(TOUCH_COUNT_REG, &n, 1) == ESP_OK ? "found" : "not answering");
}

// LVGL asks every LV_INDEV_DEF_READ_PERIOD ms (20): the first point, if any. The CST328 doesn't
// have a new point at every read, and reports none for a moment while the finger is still down:
// a touch only ends after RELEASE_READS reads in a row without one, so a tap is one tap.
#define RELEASE_READS 3

static void touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    static lv_coord_t last_x, last_y;
    static int missing = RELEASE_READS;
    uint8_t n = 0, p[27];
    bool down = false;
    if (touch_read(TOUCH_COUNT_REG, &n, 1) == ESP_OK) {
        n &= 0x0f;
        if (n && n <= 5 && touch_read(TOUCH_XY_REG, p, sizeof p) == ESP_OK) {
            last_x = p[1] << 4 | p[3] >> 4;
            last_y = p[2] << 4 | (p[3] & 0x0f);
            if (last_x >= LCD_W)
                last_x = LCD_W - 1;
            if (last_y >= LCD_H)
                last_y = LCD_H - 1;
            down = true;
        }
        touch_write(TOUCH_COUNT_REG, 0);
    }
    missing = down ? 0 : missing < RELEASE_READS ? missing + 1 : missing;
    data->state = missing < RELEASE_READS ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
    data->point.x = last_x;
    data->point.y = last_y;
}

static void tick(void *arg) { lv_tick_inc(2); }

void display_init(void)
{
    display_backlight(0); // dark until the first picture is drawn
    lcd_init();
    touch_init();
    lv_init();
    shadow = heap_caps_calloc(LCD_W * LCD_H, 2, MALLOC_CAP_SPIRAM);
    size_t bytes = LCD_W * BUF_LINES * sizeof(lv_color_t);
    lv_color_t *b1 = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lv_color_t *b2 = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    assert(b1 && b2);
    lv_disp_draw_buf_init(&draw_buf, b1, b2, LCD_W * BUF_LINES);
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = LCD_W;
    disp_drv.ver_res = LCD_H;
    disp_drv.flush_cb = flush;
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);
    lv_indev_drv_init(&touch_drv);
    touch_drv.type = LV_INDEV_TYPE_POINTER;
    touch_drv.read_cb = touch_cb;
    lv_indev_drv_register(&touch_drv);
    const esp_timer_create_args_t t = { .callback = tick, .name = "lv_tick" };
    esp_timer_handle_t h;
    ESP_ERROR_CHECK(esp_timer_create(&t, &h));
    ESP_ERROR_CHECK(esp_timer_start_periodic(h, 2000));
}
