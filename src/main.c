// Mounts the SD card, describes every .vgm / .vgz file in its root folder and plays them in turn,
// with the Atari .sap files (POKEY music) among them.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "board.h"

#define MOUNT "/sd"

static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static bool sd_mount(void)
{
    spi_bus_config_t bus = {
        .mosi_io_num = SD_MOSI,
        .miso_io_num = SD_MISO,
        .sclk_io_num = SD_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK)
        return false;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = SD_CS;
    slot.host_id = SPI2_HOST;
    esp_vfs_fat_sdmmc_mount_config_t cfg = { .format_if_mount_failed = false, .max_files = 4 };
    sdmmc_card_t *card;
    // After a reset the card can still be part-way through a command: try a few times.
    esp_err_t err = ESP_FAIL;
    for (int tries = 0; tries < 3 && err != ESP_OK; tries++) {
        if (tries)
            vTaskDelay(pdMS_TO_TICKS(200));
        err = esp_vfs_fat_sdspi_mount(MOUNT, &host, &slot, &cfg, &card);
    }
    if (err != ESP_OK) {
        printf("SD card: mount failed (%s)\n", esp_err_to_name(err));
        return false;
    }
    sdmmc_card_print_info(stdout, card);
    return true;
}

// Prints the GD3 tag's English track and game names.
static void print_gd3(const uint8_t *vgm, size_t size)
{
    uint32_t off = u32(vgm + 0x14);
    if (!off || 0x14 + off + 12 > size || memcmp(vgm + 0x14 + off, "Gd3 ", 4))
        return;
    const uint8_t *p = vgm + 0x14 + off + 12, *end = vgm + size;
    static const char *what[] = { "Track", NULL, "Game", NULL, "System", NULL, "Author" };
    for (int field = 0; field < 7 && p + 1 < end; field++) {
        char text[80];
        size_t n = 0;
        for (; p + 1 < end && (p[0] | p[1]); p += 2)
            if (n < sizeof text - 1)
                text[n++] = p[1] || p[0] > 0x7e ? '?' : p[0]; // ASCII only
        p += 2;
        text[n] = 0;
        if (what[field])
            printf("  %-7s %s\n", what[field], text);
    }
}

// Prints what is in a VGM file.
static void describe(const char *path)
{
    int64_t t = esp_timer_get_time();
    size_t size;
    uint8_t *vgm = vgm_load(path, &size);
    if (!vgm) {
        printf("%s: not a VGM file, or damaged\n", path);
        return;
    }
    printf("%s: %u bytes unpacked in %lld ms\n", path, (unsigned)size, (esp_timer_get_time() - t) / 1000);
    uint32_t ver = u32(vgm + 8), samples = u32(vgm + 0x18), loop = u32(vgm + 0x20);
    printf("  VGM %lx.%02lx, %lu:%02lu long, loop %lu.%lu s\n", (unsigned long)(ver >> 8),
           (unsigned long)(ver & 0xff), (unsigned long)(samples / 44100 / 60),
           (unsigned long)(samples / 44100 % 60), (unsigned long)(loop / 44100),
           (unsigned long)(loop % 44100 / 4410));
    uint32_t data = ver >= 0x150 && u32(vgm + 0x34) ? 0x34 + u32(vgm + 0x34) : 0x40;
    static const struct { uint32_t at; const char *name; } chips[] = {
        { 0x0c, "SN76489" }, { 0x10, "YM2413" }, { 0x2c, "YM2612" }, { 0x30, "YM2151" },
        { 0x38, "SegaPCM" }, { 0x44, "YM2203" }, { 0x4c, "YM2610" }, { 0x98, "OKIM6295" },
    };
    for (int i = 0; i < sizeof chips / sizeof chips[0]; i++)
        if (chips[i].at + 4 <= data && u32(vgm + chips[i].at))
            printf("  %-7s %lu Hz\n", chips[i].name, (unsigned long)(u32(vgm + chips[i].at) & 0x3fffffff));
    print_gd3(vgm, size);
    free(vgm);
}

#define MAX_FILES 32
static char *names[MAX_FILES];

static void play_task(void *arg)
{
    int count = (int)(intptr_t)arg;
    for (;;)
        for (int i = 0; i < count; i++) {
            size_t size;
            const char *dot = strrchr(names[i], '.');
            bool sap = dot && !strcasecmp(dot, ".sap");
            uint8_t *data = sap ? file_load(names[i], &size) : vgm_load(names[i], &size);
            if (!data)
                continue;
            printf("\nNow playing %s\n", names[i]);
            if (sap)
                sap_play(data, size);
            else
                vgm_play(data, size, 1);
            free(data);
        }
}

void app_main(void)
{
    led_init();
    led_set(0, 0, 40); // blue: working
    led_disco = true;
    vTaskDelay(pdMS_TO_TICKS(500)); // let the serial monitor catch up
    printf("VGM sound card\n");
    if (!sd_mount()) {
        led_set(40, 0, 0); // red: failed
        return;
    }
    DIR *dir = opendir(MOUNT);
    struct dirent *e;
    int found = 0;
    while (dir && (e = readdir(dir)) && found < MAX_FILES) {
        const char *dot = strrchr(e->d_name, '.');
        if (dot && (!strcasecmp(dot, ".vgm") || !strcasecmp(dot, ".vgz"))) {
            char path[300];
            snprintf(path, sizeof path, MOUNT "/%s", e->d_name);
            describe(path);
            names[found++] = strdup(path);
        } else if (dot && !strcasecmp(dot, ".sap")) {
            char path[300];
            snprintf(path, sizeof path, MOUNT "/%s", e->d_name);
            printf("%s: Atari SAP file\n", path);
            names[found++] = strdup(path);
        }
    }
    if (dir)
        closedir(dir);
    printf("%d tunes\n", found);
    if (!found) {
        led_set(40, 0, 40); // purple: no tunes
        return;
    }
    xTaskCreatePinnedToCore(play_task, "play", 8192, (void *)(intptr_t)found, 10, NULL, 1);
}
