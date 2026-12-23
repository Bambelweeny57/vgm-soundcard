// The touch screen player (Waveshare ESP32-S3-Touch-LCD-2.8): mounts the TF card, starts the screen
// and the UI (ui.c, core 0) and plays what the UI asks for (the player task, core 1; VGM tunes also
// use core 0 for half their FM channels, as on the standalone player).
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "board.h"
#include "touch28.h"

now_info now_playing;
volatile uint32_t now_serial;
volatile bool player_busy;

static SemaphoreHandle_t lock;
static TaskHandle_t player;
static char **list;          // the playlist (paths), owned here
static int list_n;
static int cur = -1;         // its tune playing (or last played)
static volatile int req = -1; // the tune asked for next (-1: none)

void player_lock(void) { xSemaphoreTake(lock, portMAX_DELAY); }
void player_unlock(void) { xSemaphoreGive(lock); }

static void ask(int index) // with the lock held
{
    req = index;
    vgm_pause = false;
    vgm_stop = true; // ends the tune playing, if any
    xTaskNotifyGive(player);
}

void player_play(char **paths, int count, int index)
{
    player_lock();
    for (int i = 0; i < list_n; i++)
        free(list[i]);
    free(list);
    list = paths;
    list_n = count;
    cur = -1;
    ask(index);
    player_unlock();
}

void player_stop(void)
{
    player_lock();
    req = -1;
    vgm_pause = false;
    vgm_stop = true;
    player_unlock();
}

void player_prev(void)
{
    player_lock();
    if (cur >= 0)
        ask(vgm_played < 3 && cur > 0 ? cur - 1 : cur);
    player_unlock();
}

void player_next(void) // after the last tune: back to the first
{
    player_lock();
    if (cur >= 0 && list_n > 0)
        ask(cur + 1 < list_n ? cur + 1 : 0);
    player_unlock();
}

void player_resume(void)
{
    player_lock();
    if (cur >= 0)
        ask(cur);
    player_unlock();
}

int player_index(int *count)
{
    *count = list_n;
    return cur;
}

static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// Copies a UTF-16 GD3 string as ASCII (the screen's font has no more), returning the next one.
static const uint8_t *gd3_text(const uint8_t *p, const uint8_t *end, char *to, size_t len)
{
    size_t n = 0;
    for (; p + 1 < end && (p[0] | p[1]); p += 2)
        if (n < len - 1)
            to[n++] = p[1] || p[0] < 0x20 || p[0] > 0x7e ? '?' : p[0];
    to[n] = 0;
    return p + 2;
}

static void vgm_describe(const uint8_t *vgm, size_t size, now_info *in)
{
    uint32_t samples = u32(vgm + 0x18), loop = u32(vgm + 0x1c) ? u32(vgm + 0x20) : 0;
    in->length = (samples + loop) / 44100; // vgm_play(..., 1): the tune, then its loop once more
    uint32_t off = u32(vgm + 0x14);
    if (!off || 0x14 + off + 12 > size || memcmp(vgm + 0x14 + off, "Gd3 ", 4))
        return;
    const uint8_t *p = vgm + 0x14 + off + 12, *end = vgm + size;
    char skip[96], date[32];
    p = gd3_text(p, end, in->title, sizeof in->title);
    p = gd3_text(p, end, skip, sizeof skip);
    p = gd3_text(p, end, in->game, sizeof in->game);
    p = gd3_text(p, end, skip, sizeof skip);
    p = gd3_text(p, end, in->system, sizeof in->system);
    p = gd3_text(p, end, skip, sizeof skip);
    p = gd3_text(p, end, in->author, sizeof in->author);
    p = gd3_text(p, end, skip, sizeof skip);
    gd3_text(p, end, date, sizeof date);
    if (*date) {
        size_t n = strlen(in->system);
        snprintf(in->system + n, sizeof in->system - n, "%s%s", n ? ", " : "", date);
    }
}

// The SAP header's NAME, AUTHOR and DATE (text lines up to the binary part).
static void sap_describe(const uint8_t *sap, size_t size, now_info *in)
{
    size_t at = 0;
    while (at < size && sap[at] != 0xff) {
        char line[128];
        size_t n = 0;
        for (; at < size && sap[at] != '\n'; at++)
            if (sap[at] != '\r' && n < sizeof line - 1)
                line[n++] = sap[at] < 0x20 || sap[at] > 0x7e ? '?' : sap[at];
        at++;
        line[n] = 0;
        char *val = strchr(line, ' ');
        if (!val)
            continue;
        *val++ = 0;
        while (*val == ' ' || *val == '"')
            val++;
        char *q = strrchr(val, '"');
        if (q)
            *q = 0;
        if (!strcmp(line, "NAME"))
            snprintf(in->title, sizeof in->title, "%s", val);
        else if (!strcmp(line, "AUTHOR"))
            snprintf(in->game, sizeof in->game, "%s", val);
        else if (!strcmp(line, "DATE"))
            snprintf(in->system, sizeof in->system, "Atari 8-bit, %s", val);
    }
}

static void on_started(bool ok, const char *chips)
{
    player_lock();
    snprintf(now_playing.chips, sizeof now_playing.chips, "%s", ok ? chips : "nothing it can play");
    if (vgm_songs > 0 && now_playing.sap)
        now_playing.length = vgm_length;
    now_serial++;
    player_unlock();
}

static void player_task(void *arg)
{
    for (;;) {
        vgm_stop = false; // before taking the request: a newer one stops the tune again
        player_lock();
        int i = req;
        req = -1;
        char path[300] = "";
        if (i >= 0 && i < list_n) {
            snprintf(path, sizeof path, "%s", list[i]);
            cur = i;
        }
        if (*path) {
            memset(&now_playing, 0, sizeof now_playing);
            const char *slash = strrchr(path, '/');
            snprintf(now_playing.file, sizeof now_playing.file, "%s", slash ? slash + 1 : path);
            const char *dot = strrchr(path, '.');
            now_playing.sap = dot && !strcasecmp(dot, ".sap");
            now_playing.loading = true;
            player_busy = true;
            vgm_played = 0;
            vgm_songs = 0;
            now_serial++;
        }
        player_unlock();
        if (!*path) {
            player_busy = false;
            now_serial++;
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        printf("\nNow playing %s\n", path);
        size_t size;
        bool sap = now_playing.sap;
        uint8_t *data = sap ? file_load(path, &size) : vgm_load(path, &size);
        now_info info = now_playing;
        if (data) {
            if (sap)
                sap_describe(data, size, &info);
            else
                vgm_describe(data, size, &info);
        }
        if (!*info.title) { // no tag: the file name without its extension
            snprintf(info.title, sizeof info.title, "%s", info.file);
            char *d = strrchr(info.title, '.');
            if (d)
                *d = 0;
        }
        info.loading = false;
        info.failed = !data;
        player_lock();
        now_playing = info;
        now_serial++;
        player_unlock();
        bool ok = false;
        if (data && !vgm_stop) {
            ok = sap ? sap_play(data, size) : vgm_play(data, size, 1);
            free(data);
        } else
            free(data);
        player_lock();
        if (!ok && !vgm_stop) {
            now_playing.failed = true;
            now_serial++;
        }
        if (!vgm_stop && req < 0 && cur + 1 < list_n) // it ended by itself: on to the next tune
            req = cur + 1;
        player_unlock();
        if (!ok && !vgm_stop)
            vTaskDelay(pdMS_TO_TICKS(1500)); // long enough to see that it failed
    }
}

char sd_label[12]; // the card's volume name ("VGM"), or empty

static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | (uint32_t)le16(p + 2) << 16; }

// The card's volume name. FatFs here is built without f_getlabel, so it is read from the card:
// the volume entry in the root folder (where Windows keeps it), else the boot sector's copy.
static void read_label(sdmmc_card_t *card)
{
    uint8_t *s = heap_caps_malloc(512, MALLOC_CAP_DMA);
    if (!s)
        return;
    uint32_t start = 0; // the partition's first sector (0: no partition table)
    if (sdmmc_read_sectors(card, s, 0, 1) != ESP_OK)
        goto done;
    if (!(s[0] == 0xEB || s[0] == 0xE9) && s[510] == 0x55 && s[511] == 0xAA) {
        start = le32(s + 446 + 8); // the first partition
        if (sdmmc_read_sectors(card, s, start, 1) != ESP_OK)
            goto done;
    }
    uint32_t bytes = le16(s + 11), per_cluster = s[13], reserved = le16(s + 14), fats = s[16];
    uint32_t root_entries = le16(s + 17), fat_size = le16(s + 22) ? le16(s + 22) : le32(s + 36);
    if (bytes != 512 || !per_cluster || !fats)
        goto done;
    bool fat32 = root_entries == 0;
    char boot[12] = "";
    memcpy(boot, s + (fat32 ? 71 : 43), 11);
    uint32_t root, sectors; // the root folder's first sector, and how many to look through
    if (fat32) {
        root = start + reserved + fats * fat_size + (le32(s + 44) - 2) * per_cluster;
        sectors = per_cluster; // its first cluster: the volume entry is normally the first
    } else {
        root = start + reserved + fats * fat_size;
        sectors = (root_entries * 32 + 511) / 512;
    }
    if (sectors > 8)
        sectors = 8;
    for (uint32_t i = 0; i < sectors && !sd_label[0]; i++) {
        if (sdmmc_read_sectors(card, s, root + i, 1) != ESP_OK)
            break;
        for (int e = 0; e < 512; e += 32) {
            if (s[e] == 0)
                break; // the end of the folder
            if (s[e] != 0xE5 && (s[e + 11] & 0x0F) == 0x08) { // a volume entry, not a long name part
                memcpy(sd_label, s + e, 11);
                break;
            }
        }
    }
    if (!sd_label[0] && strncmp(boot, "NO NAME", 7))
        strcpy(sd_label, boot);
    for (int i = (int)strlen(sd_label) - 1; i >= 0 && sd_label[i] == ' '; i--)
        sd_label[i] = 0;
done:
    free(s);
}

// The TF card: SD mode (SDMMC, 1 bit) first. A card that some earlier program put in SPI mode
// stays there until its power goes off (a reset or flashing doesn't do that), and then only
// answers in SPI mode: so if SD mode fails, SPI mode on the same pins (CS = D3, MOSI = CMD,
// MISO = D0).
static bool sd_mount(void)
{
    esp_vfs_fat_sdmmc_mount_config_t cfg = { .format_if_mount_failed = false, .max_files = 4 };
    sdmmc_card_t *card;
    gpio_config_t d3 = { .pin_bit_mask = 1ULL << SD_D3, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&d3);
    gpio_set_level(SD_D3, 1); // D3 high: SD mode
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = SD_CLK;
    slot.cmd = SD_CMD;
    slot.d0 = SD_D0;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_err_t err = ESP_FAIL;
    for (int tries = 0; tries < 2 && err != ESP_OK; tries++) {
        if (tries)
            vTaskDelay(pdMS_TO_TICKS(300));
        err = esp_vfs_fat_sdmmc_mount(MOUNT, &host, &slot, &cfg, &card);
    }
    if (err != ESP_OK) {
        printf("SD card: SD mode failed (%s), trying SPI mode\n", esp_err_to_name(err));
        gpio_reset_pin(SD_D3);
        spi_bus_config_t bus = {
            .mosi_io_num = SD_CMD,
            .miso_io_num = SD_D0,
            .sclk_io_num = SD_CLK,
            .quadwp_io_num = -1,
            .quadhd_io_num = -1,
            .max_transfer_sz = 4096,
        };
        if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) == ESP_OK) {
            sdmmc_host_t spi_host = SDSPI_HOST_DEFAULT();
            spi_host.slot = SPI2_HOST;
            sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
            dev.gpio_cs = SD_D3;
            dev.host_id = SPI2_HOST;
            for (int tries = 0; tries < 2 && err != ESP_OK; tries++) {
                if (tries)
                    vTaskDelay(pdMS_TO_TICKS(300));
                err = esp_vfs_fat_sdspi_mount(MOUNT, &spi_host, &dev, &cfg, &card);
            }
        }
    }
    if (err != ESP_OK) {
        printf("SD card: mount failed (%s)\n", esp_err_to_name(err));
        return false;
    }
    sdmmc_card_print_info(stdout, card);
    read_label(card);
    printf("SD card label: %s\n", sd_label[0] ? sd_label : "(none)");
    return true;
}

bool sd_ok;

void app_main(void)
{
    gpio_config_t hold = { .pin_bit_mask = 1ULL << PWR_HOLD, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&hold);
    gpio_set_level(PWR_HOLD, 1); // stay on when running from the battery
    printf("VGM player (touch screen)\n");
    lock = xSemaphoreCreateMutex();
    led_disco = true;
    vgm_started = on_started;
    sd_ok = sd_mount();
    display_init();
    power_init();
    xTaskCreatePinnedToCore(player_task, "play", 8192, NULL, 10, &player, 1);
    ui_start();
}
