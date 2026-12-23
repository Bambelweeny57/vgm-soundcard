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
//    A plain charger (no PC to talk to) also shows by the jump it gives the voltage when it is
//    plugged in (60 mV in 4 s). Once seen, USB counts until the voltage drops fast (60 mV in
//    4 s: unplugging) or the PC goes away, so a charger near the end of a charge, when the
//    voltage hardly rises any more, still counts. Plugging in or out (the PC appearing or going,
//    or those jumps) holds the percentage until the voltage is steady again: the charger's lift
//    comes and goes at once, but the slow smoothing takes half a minute to follow it (and the
//    charging correction would be applied to the wrong voltage meanwhile: 82% read 65% on
//    plugging in), and after unplugging the cell first sags under the board's load and then
//    creeps back up for a while (the percentage dipped ~10% and came back). The first
//    LIGHT_SECS use light smoothing; then every 10 s the voltage is compared with 10 s before,
//    and the hold ends when it moved less than STEADY_MV (at least HOLD_MIN_SECS, at most
//    HOLD_MAX_SECS).
//  - no battery: with no LiPo the charger holds the battery pin at its full voltage (4.2 V,
//    measured), just like a full LiPo on the charger. A LiPo shows itself by reading below
//    4.10 V at some point (the no-LiPo pin never goes that low); until then, 4.17 V or more
//    shows only USB. That is remembered in NVS ("lipo" in the settings' namespace), so a restart
//    on USB with a nearly full LiPo still knows it is there.
//  - charging: USB and a LiPo. The charger holds the cell at 4.2 V while the current tapers (the
//    red LED stays on), so the voltage alone can't say it's done; when it is, the board runs
//    from the cell and its voltage falls while still on USB: that ends the bolt.
//  - full: on USB with a LiPo at 4.17 V or more (the same latch as above, until below 4.14 V):
//    100% and no bolt. A full cell resting on USB reads about 4.18 V (measured), the same as one
//    still being topped up at the end of a charge, so the two can't be told apart; the bolt
//    goes a little before the red LED does (the user's choice, 2026-12-23).
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_system.h"
#include "nvs.h"
#include "board.h"
#include "touch28.h"

#define BAT_CHANNEL ADC_CHANNEL_7 // GPIO 8
#define BAT_SCALE (3.0f / 0.9945f) // the divider, and Waveshare's correction
#define HOLD_OFF_MS 2000 // hold PWR this long to switch off
#define USB_ONLY_MV 4170 // at or above this: on USB, with no LiPo or a full one (see above)
#define USB_GONE_MV 4140 // ... until below this ...
#define USB_GONE_SECS 10 // ... for this long
#define LIPO_BELOW_MV 4100 // a reading below this: a LiPo is fitted (see above)
#define UNPLUG_MV 60 // a drop this fast (in the lightly smoothed voltage) ...
#define UNPLUG_SECS 4 // ... over this many seconds: USB unplugged
#define PLUG_MV 60 // a rise this fast over the same time: USB plugged in (a charger lifted it ~120 mV at 82%)
#define LIGHT_SECS 5 // after plugging in or out: light smoothing for this long ...
#define HOLD_MIN_SECS 10 // ... the percentage held at least this long ...
#define HOLD_MAX_SECS 120 // ... and at most this long ...
#define STEADY_MV 10 // ... until the voltage moves less than this in 10 s
#define MOVING_MV 40 // the light and slow smoothings this far apart: the voltage is on the move
// While charging, the charger lifts the battery's voltage above its resting voltage, so the
// percentage would read high (measured: 4131 mV charging, about 3.99 V at rest once unplugged).
// The lift is CHARGE_LIFT_MV while the charge current is full; near the end the charger holds
// 4.2 V and the current tapers, so the lift shrinks to nothing between LIFT_TAPER_MV and 4.2 V.
// Measured: 4131 mV charging, ~3.99 V at rest (141); 4159 mV charging, ~4.03 V at rest (~130).
#define CHARGE_LIFT_MV 140
#define LIFT_TAPER_MV 4150
#define DONE_FALL_MV 25 // on USB, a fall this big over the last 2 minutes: charged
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
    // the top at 4.15 V: a full LiPo rests at 4.15-4.18 V
    static const int curve[][2] = { { 4150, 100 }, { 4100, 90 }, { 4000, 79 }, { 3900, 66 }, { 3800, 52 },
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

// "A LiPo is fitted", kept in NVS. settings.c starts NVS from the UI task, after this one has
// started: until it has, reading or writing fails and is tried again the next second.
#define NVS_NS "player"
static int lipo_stored(void) // 1 yes, 0 no, -1 can't tell yet
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return 0; // nothing saved at all yet
    if (err != ESP_OK)
        return -1;
    uint8_t v = 0;
    err = nvs_get_u8(h, "lipo", &v);
    nvs_close(h);
    return err == ESP_OK ? v != 0 : err == ESP_ERR_NVS_NOT_FOUND ? 0 : -1;
}

static bool lipo_store(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
        return false;
    bool ok = nvs_set_u8(h, "lipo", 1) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    printf("LiPo fitted: remembered\n");
    return ok;
}

static void power_task(void *arg)
{
    int trend[TREND_N], trend_n = 0, ticks = 0, held = 0, mv = 0, low_secs = 0;
    bool high = false; // the charger is holding the battery pin up (see the top)
    bool lipo = power.mv >= NO_BATTERY_BELOW && power.mv < LIPO_BELOW_MV; // a LiPo is fitted
    int stored = -1; // the same in NVS: -1 not read yet
    bool usb = power.usb; // USB power, latched (see the top)
    int recent[UNPLUG_SECS + 1] = { 0 }, recent_n = 0; // the last seconds' voltages (lightly smoothed)
    int fast = 0; // lightly smoothed, for plugging in and out
    bool pc_was = usb_serial_jtag_is_connected();
    bool free_move = true; // the percentage may move either way (see where it is set)
    int hold = 0, hold_ref = 0; // seconds the percentage has been held after plugging in or out (0: not
                                // held), and the voltage at the last 10 s check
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
            // smoothed: the music's load makes it jump about; lightly while settling
            mv = !mv ? now : hold && hold <= LIGHT_SECS ? (mv + now) / 2 : (mv * 7 + now) / 8;
            fast = fast ? (fast + now) / 2 : now;
            if (ticks % (20 * TREND_SECS) == 1) {
                if (trend_n == TREND_N) {
                    for (int i = 1; i < TREND_N; i++)
                        trend[i - 1] = trend[i];
                    trend_n--;
                }
                trend[trend_n++] = mv;
            }
            bool rising = trend_n == TREND_N && trend[TREND_N - 1] - trend[0] >= TREND_RISE_MV;
            bool falling = trend_n == TREND_N && trend[0] - trend[TREND_N - 1] >= DONE_FALL_MV;
            if (mv >= NO_BATTERY_BELOW && mv < LIPO_BELOW_MV)
                lipo = true;
            if (stored < 0 && (stored = lipo_stored()) == 1)
                lipo = true;
            if (stored == 0 && lipo && lipo_store())
                stored = 1;
            if (mv >= USB_ONLY_MV) {
                high = true;
                low_secs = 0;
            } else if (high && mv < USB_GONE_MV && ++low_secs >= USB_GONE_SECS)
                high = false;
            // unplugged: a fast drop (the charger's lift goes at once)
            for (int i = UNPLUG_SECS; i > 0; i--)
                recent[i] = recent[i - 1];
            recent[0] = fast;
            if (recent_n <= UNPLUG_SECS)
                recent_n++;
            bool pc = usb_serial_jtag_is_connected();
            bool dropped = recent_n > UNPLUG_SECS && recent[UNPLUG_SECS] - fast >= UNPLUG_MV;
            bool jumped = recent_n > UNPLUG_SECS && fast - recent[UNPLUG_SECS] >= PLUG_MV;
            if (pc_was && !pc)
                dropped = true; // the PC went away: unplugged
            bool plugged = !pc_was && pc; // a PC appeared: plugged in
            pc_was = pc;
            if (hold && ++hold % 10 == 0) {
                if ((hold >= HOLD_MIN_SECS && abs(mv - hold_ref) < STEADY_MV) || hold >= HOLD_MAX_SECS)
                    hold = 0;
                else
                    hold_ref = mv;
            }
            if (dropped && (usb || high)) {
                usb = high = false;
                trend_n = 0; // start the trend afresh: the drop isn't a charge ending
                hold = 1;
                hold_ref = mv;
                free_move = true;
            }
            if ((jumped || plugged) && !usb) {
                trend_n = 0; // the jump isn't a charge's rise: start the trend afresh
                hold = 1;
                hold_ref = mv;
                free_move = true;
            }
            if (rising || high || jumped)
                usb = true;
            power.mv = mv;
            power.usb = usb || pc;
            power.battery = mv >= NO_BATTERY_BELOW && (lipo || !high);
            bool was_charging = power.charging;
            bool full = power.usb && lipo && high; // see the top
            power.charging = power.battery && power.usb && !falling && !full;
            if (power.charging != was_charging)
                free_move = true; // the correction comes or goes: the percentage may jump
            int rest = mv;
            if (power.charging) { // the bolt and this go together
                int lift = mv <= LIFT_TAPER_MV ? CHARGE_LIFT_MV
                    : mv >= 4200 ? 0 : CHARGE_LIFT_MV * (4200 - mv) / (4200 - LIFT_TAPER_MV);
                rest = mv - lift;
            }
            // else hold it while the voltage settles, or moves fast (a plug going in or out
            // before the jump or drop is clear). One way only, so it doesn't tick back and forth
            // by a point (1% is only 8-10 mV): up while charging, down otherwise; either way
            // once after start-up, plugging in or out, or the bolt coming or going.
            if (!hold && abs(fast - mv) < MOVING_MV) {
                int now_pc = full ? 100 : percent(rest);
                if (free_move || (power.charging ? now_pc > power.percent : now_pc < power.percent))
                    power.percent = now_pc;
                free_move = false;
            }
            if (ticks % (20 * 60) == 1)
                printf("Battery %d mV (%d%%)%s%s%s\n", mv, power.percent, power.usb ? ", USB" : "",
                    lipo ? ", LiPo" : "", power.charging ? ", charging" : "");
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
