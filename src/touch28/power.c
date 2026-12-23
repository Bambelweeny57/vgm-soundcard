// The touch screen player's power: the battery level, USB power and charging, and the PWR button.
//
// From Waveshare's schematic: the LiPo's voltage comes to GPIO 8 (ADC1 channel 7) through a
// 200k / 100k divider (x3). The PWR button pulls GPIO 6 low; pressing it on battery power also
// switches the board on, and GPIO 7 (PWR_HOLD) high keeps it on. Low lets go: off.
//
// Nothing tells the ESP32 directly that USB power is there or that the battery charges (the
// charger's STAT pin only drives the red LED), so:
//  - USB: a PC on the USB port (its start-of-frame packets), a battery voltage that keeps
//    rising (a plain USB charger), or the battery pin at 4.17 V or more: only the charger holds
//    it that high (a LiPo alone sags below that at once under the board's load). That last one
//    also covers a PC that powers the port but isn't talking yet (a laptop starting up).
//    It counts until the voltage has stayed below 4.14 V for 10 s, so the icon doesn't flicker.
//  - charging: USB, and the battery below 4.15 V; above that it counts as full.
//  - no battery: with no LiPo the charger holds the battery pin at its full voltage (4.2 V,
//    measured), just like a full LiPo on the charger. So at 4.17 V or more the screen shows
//    only USB: it runs from USB either way.
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_system.h"
#include "board.h"
#include "touch28.h"

#define BAT_CHANNEL ADC_CHANNEL_7 // GPIO 8
#define BAT_SCALE (3.0f / 0.9945f) // the divider, and Waveshare's correction
#define HOLD_OFF_MS 2000 // hold PWR this long to switch off
#define FULL_MV 4150
#define USB_ONLY_MV 4170 // at or above this: on USB, with no LiPo or a full one (see above)
#define USB_GONE_MV 4140 // ... until below this ...
#define USB_GONE_SECS 10 // ... for this long
#define NO_BATTERY_BELOW 2800 // a reading this low: nothing there at all
#define TREND_SECS 30 // a voltage sample every 30 s ...
#define TREND_N 5 // ... the last 2 minutes compared
#define TREND_RISE_MV 15

volatile power_info power;

static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t cali;

static int read_mv(void)
{
    int sum = 0, n = 0;
    for (int i = 0; i < 16; i++) {
        int raw, mv;
        if (adc_oneshot_read(adc, BAT_CHANNEL, &raw) != ESP_OK)
            continue;
        if (cali && adc_cali_raw_to_voltage(cali, raw, &mv) == ESP_OK)
            sum += mv;
        else
            sum += raw * 3100 / 4095; // uncalibrated: roughly 0-3.1 V at 12 dB
        n++;
    }
    return n ? (int)(sum / n * BAT_SCALE) : 0;
}

// A LiPo's voltage at rest against its charge (a typical curve; good to about 10%)
static int percent(int mv)
{
    static const int curve[][2] = { { 4200, 100 }, { 4100, 90 }, { 4000, 79 }, { 3900, 66 }, { 3800, 52 },
        { 3750, 42 }, { 3700, 32 }, { 3650, 22 }, { 3600, 14 }, { 3500, 6 }, { 3300, 0 } };
    if (mv >= curve[0][0])
        return 100;
    for (int i = 1; i < (int)(sizeof curve / sizeof curve[0]); i++)
        if (mv >= curve[i][0])
            return curve[i][1] + (mv - curve[i][0]) * (curve[i - 1][1] - curve[i][1]) / (curve[i - 1][0] - curve[i][0]);
    return 0;
}

static void power_off(void)
{
    printf("Switching off\n");
    player_stop();
    ui_save_now();
    display_backlight(0);
    vTaskDelay(pdMS_TO_TICKS(300)); // the player stops, the settings are written
    gpio_set_level(PWR_HOLD, 0);
    vTaskDelay(pdMS_TO_TICKS(1500));
    // Still running: USB power keeps the board on. Stay dark and silent until PWR is pressed again.
    printf("On USB power: dark until PWR is pressed\n");
    while (gpio_get_level(PWR_KEY) == 0) // let go of the button first
        vTaskDelay(pdMS_TO_TICKS(50));
    while (gpio_get_level(PWR_KEY) == 1)
        vTaskDelay(pdMS_TO_TICKS(50));
    esp_restart();
}

static volatile bool off_requested;
void power_off_request(void) { off_requested = true; }

static void power_task(void *arg)
{
    int trend[TREND_N], trend_n = 0, ticks = 0, held = 0, mv = 0, low_secs = 0;
    bool high = false; // the charger is holding the battery pin up (see the top)
    bool armed = false; // the button is let go of once after power-on (it may be what switched us on)
    for (;;) {
        bool down = gpio_get_level(PWR_KEY) == 0;
        if (!down)
            armed = true;
        held = armed && down ? held + 50 : 0;
        if (held >= HOLD_OFF_MS || off_requested)
            power_off();
        if (ticks++ % 20 == 0) { // once a second
            int now = read_mv();
            mv = mv ? (mv * 7 + now) / 8 : now; // smoothed: the music's load makes it jump about
            if (ticks % (20 * TREND_SECS) == 1) {
                if (trend_n == TREND_N) {
                    for (int i = 1; i < TREND_N; i++)
                        trend[i - 1] = trend[i];
                    trend_n--;
                }
                trend[trend_n++] = mv;
            }
            bool rising = trend_n == TREND_N && trend[TREND_N - 1] - trend[0] >= TREND_RISE_MV;
            if (mv >= USB_ONLY_MV) {
                high = true;
                low_secs = 0;
            } else if (high && mv < USB_GONE_MV && ++low_secs >= USB_GONE_SECS)
                high = false;
            bool usb = usb_serial_jtag_is_connected() || rising || high;
            power.mv = mv;
            power.percent = percent(mv);
            power.usb = usb;
            power.battery = mv >= NO_BATTERY_BELOW && !high;
            power.charging = power.battery && usb && mv < FULL_MV;
            if (ticks % (20 * 60) == 1)
                printf("Battery %d mV (%d%%)%s%s\n", mv, power.percent, usb ? ", USB" : "", power.charging ? ", charging" : "");
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void power_init(void)
{
    gpio_config_t key = { .pin_bit_mask = 1ULL << PWR_KEY, .mode = GPIO_MODE_INPUT }; // pulled up on the board
    gpio_config(&key);
    adc_oneshot_unit_init_cfg_t unit = { .unit_id = ADC_UNIT_1 };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit, &adc));
    adc_oneshot_chan_cfg_t ch = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, BAT_CHANNEL, &ch));
    adc_cali_curve_fitting_config_t c = { .unit_id = ADC_UNIT_1, .chan = BAT_CHANNEL, .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT };
    if (adc_cali_create_scheme_curve_fitting(&c, &cali) != ESP_OK)
        cali = NULL;
    power.mv = read_mv();
    power.percent = percent(power.mv);
    power.usb = usb_serial_jtag_is_connected() || power.mv >= USB_ONLY_MV;
    power.battery = power.mv >= NO_BATTERY_BELOW && power.mv < USB_ONLY_MV;
    printf("Battery %d mV at start\n", power.mv);
    xTaskCreatePinnedToCore(power_task, "power", 3072, NULL, 2, NULL, 0);
}
