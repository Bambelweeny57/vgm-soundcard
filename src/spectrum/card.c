// The VGM sound card driven by a ZX Spectrum: the commands of boards/spectrum/z80/PROTOCOL.md (version 1),
// answered through the mailbox (mailbox.c), tunes played by the same player as the standalone
// firmware (vgmplay.cpp), and the menu (boards/spectrum/z80/menu.asm) fed into the Spectrum's RAM by the
// loader at power-on and at every reset. tools/pc/cardemu.py does the same on a PC.
//
// One task (the card task, core 0) owns everything: it takes events from a queue (bytes from
// the Spectrum, resets, tunes ending), runs the commands and sends the replies. Tunes play in
// the player task on core 1 (with a helper on core 0, as in the standalone player).
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "board.h"
#include "card.h"
#include "mailbox.h"

#define VERSION 1
#define NAME "VGM sound card"
#define MOUNT "/sd"
#define MENU_FILE MOUNT "/spectrum.bin" // if present, loaded instead of the built-in menu
#define MENU_ADDR 0x8000                // where the menu goes, and runs
#define LOOPS 1                         // a tune's loop is played once, as in the standalone player
#define MAX_ENTRIES 2000
#define COMMAND_GAP_US 1000000          // a command's bytes all come within this: else start again
#define REPLY_TIMEOUT_MS 2000           // as long as the menu waits

extern const uint8_t menu_start[] asm("_binary_menu_bin_start");
extern const uint8_t menu_end[] asm("_binary_menu_bin_end");

static QueueHandle_t events;
static bool sd_ok;

// ---------------------------------------------------------------- the SD card

static bool sd_mount(void)
{
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_SD_MOSI,
        .miso_io_num = PIN_SD_MISO,
        .sclk_io_num = PIN_SD_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK)
        return false;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = PIN_SD_CS;
    slot.host_id = SPI2_HOST;
    esp_vfs_fat_sdmmc_mount_config_t cfg = { .format_if_mount_failed = false, .max_files = 4 };
    sdmmc_card_t *card;
    esp_err_t err = ESP_FAIL;
    for (int tries = 0; tries < 3 && err != ESP_OK; tries++) { // after a reset it can be mid-command
        if (tries)
            vTaskDelay(pdMS_TO_TICKS(200));
        err = esp_vfs_fat_sdspi_mount(MOUNT, &host, &slot, &cfg, &card);
    }
    if (err != ESP_OK) {
        printf("SD card: mount failed (%s)\n", esp_err_to_name(err));
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- text for the Spectrum

// Latin-1 letters (U+00C0-U+00FF) without their accents; '?' for the rest
static const char latin1[] = "AAAAAA?CEEEEIIII?NOOOOO??UUUUY??aaaaaa?ceeeeiiii?nooooo??uuuuy?y";

static char ascii_char(uint32_t c)
{
    if (c >= 32 && c < 127)
        return c;
    if (c >= 0xC0 && c <= 0xFF)
        return latin1[c - 0xC0];
    return '?';
}

// UTF-8 (file names) to plain ASCII, at most `size` characters. Returns the length.
static int ascii_utf8(const char *s, char *out, int size)
{
    int n = 0;
    const uint8_t *p = (const uint8_t *)s;
    while (*p && n < size) {
        uint32_t c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more)
            c &= 0x3F >> more;
        for (; more && (*p & 0xC0) == 0x80; more--)
            c = c << 6 | (*p++ & 0x3F);
        out[n++] = ascii_char(c);
    }
    out[n] = 0;
    return n;
}

// A reply string: a length byte, then the characters
static int put_string(uint8_t *out, const char *text)
{
    int n = strlen(text);
    if (n > 32)
        n = 32;
    out[0] = n;
    memcpy(out + 1, text, n);
    return 1 + n;
}

// ---------------------------------------------------------------- folders

typedef struct {
    char *name;
    bool dir;
} entry;

typedef struct {
    entry *e;
    int n;
} listing;

static int compare(const void *a, const void *b)
{
    const entry *x = a, *y = b;
    if (x->dir != y->dir)
        return y->dir - x->dir;     // folders first
    return strcasecmp(x->name, y->name);
}

static void free_listing(listing *l)
{
    for (int i = 0; i < l->n; i++)
        free(l->e[i].name);
    free(l->e);
    l->e = NULL;
    l->n = 0;
}

static void full_path(char *out, size_t size, const char *folder, const char *name)
{
    snprintf(out, size, "%s%s%s%s%s", MOUNT, *folder ? "/" : "", folder, name ? "/" : "", name ? name : "");
}

// Sub-folders first, then .vgm / .vgz files, each sorted by name. `folder` is relative to the
// SD card's top ("" = the top).
static void list_folder(const char *folder, listing *l)
{
    free_listing(l);
    if (!sd_ok)
        return;
    char path[300];
    full_path(path, sizeof path, folder, NULL);
    DIR *d = opendir(path);
    if (!d)
        return;
    int cap = 0;
    struct dirent *de;
    while ((de = readdir(d)) && l->n < MAX_ENTRIES) {
        const char *name = de->d_name;
        bool dir = de->d_type == DT_DIR;
        if (name[0] == '.' || !strcasecmp(name, "System Volume Information"))
            continue;
        if (!dir) {
            const char *dot = strrchr(name, '.');
            if (!dot || (strcasecmp(dot, ".vgm") && strcasecmp(dot, ".vgz")))
                continue;
        }
        if (l->n == cap) {
            cap = cap ? cap * 2 : 64;
            entry *e = realloc(l->e, cap * sizeof *e);
            if (!e)
                break;
            l->e = e;
        }
        l->e[l->n].name = strdup(name);
        l->e[l->n].dir = dir;
        if (l->e[l->n].name)
            l->n++;
    }
    closedir(d);
    qsort(l->e, l->n, sizeof *l->e, compare);
}

static char folder[256];    // the folder the Spectrum is in, relative to the top
static listing here;        // its entries

// ---------------------------------------------------------------- playing

typedef struct {
    uint8_t *vgm;
    size_t size;
    uint8_t seq;
} play_request;

static QueueHandle_t play_queue;
static SemaphoreHandle_t started, idle;
static volatile bool start_ok;
static char start_chips[40];

static bool player_busy;        // the player task has a tune (until its idle is taken)
static bool playing;            // a tune is playing, as far as the Spectrum is told
static uint8_t seq;             // tunes started, for T
static char play_folder[256];   // where the tune playing is, for the next one
static int play_index;
static char title[33], chips[26];
static uint32_t length;         // seconds, with the loop played LOOPS times

static void on_started(bool ok, const char *c)
{
    start_ok = ok;
    snprintf(start_chips, sizeof start_chips, "%s", c);
    xSemaphoreGive(started);
}

static void player_task(void *arg)
{
    for (;;) {
        play_request r;
        xQueueReceive(play_queue, &r, portMAX_DELAY);
        start_ok = false;
        vgm_play(r.vgm, r.size, LOOPS);
        bool ended = start_ok && !vgm_stop;
        free(r.vgm);
        xSemaphoreGive(idle);
        if (ended) {
            uint16_t ev = EV_TUNE_END | r.seq;
            xQueueSend(events, &ev, portMAX_DELAY);
        }
    }
}

static void stop_tune(void)
{
    if (player_busy) {
        vgm_stop = true;
        xSemaphoreTake(idle, portMAX_DELAY);
        vgm_stop = false;
        player_busy = false;
    }
    playing = false;
    led_set(0, 0, 8);
}

static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// The GD3 tag's English track name, as ASCII, or "" if there is none
static void gd3_title(const uint8_t *vgm, size_t size, char *out, int max)
{
    out[0] = 0;
    uint32_t off = size >= 0x18 ? u32(vgm + 0x14) : 0;
    if (!off || 0x14 + off + 12 > size || memcmp(vgm + 0x14 + off, "Gd3 ", 4))
        return;
    const uint8_t *p = vgm + 0x14 + off + 12, *end = vgm + size;
    int n = 0;
    for (; p + 1 < end && (p[0] | p[1]) && n < max; p += 2)
        out[n++] = ascii_char(p[0] | p[1] << 8);
    while (n && out[n - 1] == ' ')
        n--;
    out[n] = 0;
    int skip = strspn(out, " ");
    memmove(out, out + skip, n - skip + 1);
}

// Starts tune n of `in` (folder `where`). Stops whatever is playing first.
static bool start_tune(const char *where, const listing *in, int n)
{
    stop_tune();
    if (n < 0 || n >= in->n || in->e[n].dir)
        return false;
    char path[600];
    full_path(path, sizeof path, where, in->e[n].name);
    size_t size;
    int64_t t0 = esp_timer_get_time();
    uint8_t *vgm = vgm_load(path, &size);
    if (!vgm) {
        printf("   can't read %s\n", in->e[n].name);
        return false;
    }
    printf("   loaded %s in %lld ms\n", in->e[n].name, (esp_timer_get_time() - t0) / 1000);
    gd3_title(vgm, size, title, 32);
    if (!title[0]) {
        char stem[300];
        snprintf(stem, sizeof stem, "%s", in->e[n].name);
        char *dot = strrchr(stem, '.');
        if (dot)
            *dot = 0;
        ascii_utf8(stem, title, 32);
    }
    length = (u32(vgm + 0x18) + LOOPS * (uint64_t)u32(vgm + 0x20)) / 44100;

    play_request r = { vgm, size, (uint8_t)(seq + 1) };
    xSemaphoreTake(started, 0);
    player_busy = true;
    xQueueSend(play_queue, &r, portMAX_DELAY);
    xSemaphoreTake(started, portMAX_DELAY);
    if (!start_ok) {
        xSemaphoreTake(idle, portMAX_DELAY);    // the player has given up and freed it
        player_busy = false;
        printf("   nothing the engine can play in %s\n", in->e[n].name);
        return false;
    }
    seq++;
    playing = true;
    snprintf(play_folder, sizeof play_folder, "%s", where);
    play_index = n;
    snprintf(chips, sizeof chips, "%.25s", start_chips);
    printf("   playing %s (%s, %lu:%02lu)\n", title, chips, (unsigned long)(length / 60), (unsigned long)(length % 60));
    led_set(0, 12, 0);
    return true;
}

// A tune has ended: the next one in its folder, as the standalone player does (skipping any it
// can't play), or nothing at the end of the folder.
static void tune_ended(uint8_t which)
{
    if (!playing || which != seq)
        return;     // stopped, or another tune started, since
    xSemaphoreTake(idle, portMAX_DELAY);
    player_busy = false;
    playing = false;
    listing l = { 0 };
    list_folder(play_folder, &l);
    char where[256];
    snprintf(where, sizeof where, "%s", play_folder);
    for (int n = play_index + 1; n < l.n; n++)
        if (!l.e[n].dir && start_tune(where, &l, n))
            break;
    free_listing(&l);
    if (!playing)
        led_set(0, 0, 8);
}

// ---------------------------------------------------------------- commands

static uint8_t reply[128];

static void send_reply(int len)
{
    if (!mailbox_send(reply, len, REPLY_TIMEOUT_MS))
        printf("   the Spectrum didn't read the reply\n");
}

static void cmd_hello(void)
{
    printf("H  hello\n");
    folder[0] = 0;
    list_folder(folder, &here);
    reply[0] = VERSION;
    send_reply(1 + put_string(reply + 1, sd_ok ? NAME : NAME ": no SD card"));
}

static void cmd_count(void)
{
    char path[300], text[300];
    snprintf(path, sizeof path, "/%s", folder);
    int n = ascii_utf8(path, text, sizeof text - 1);
    if (n > 32) {           // a long path keeps its end
        memmove(text + 3, text + n - 29, 30);
        memcpy(text, "...", 3);
    }
    printf("C  %s: %d entries\n", text, here.n);
    reply[0] = here.n & 0xFF;
    reply[1] = here.n >> 8;
    send_reply(2 + put_string(reply + 2, text));
}

static void cmd_entry(int n)
{
    if (n >= here.n) {
        reply[0] = 0xFF;
        reply[1] = 0;
        send_reply(2);
        return;
    }
    char text[40];
    if (here.e[n].dir) {
        int len = ascii_utf8(here.e[n].name, text, 30);
        strcpy(text + len, "/");
    } else {
        char stem[300];
        snprintf(stem, sizeof stem, "%s", here.e[n].name);
        char *dot = strrchr(stem, '.');
        if (dot)
            *dot = 0;
        ascii_utf8(stem, text, 31);
    }
    reply[0] = here.e[n].dir;
    send_reply(1 + put_string(reply + 1, text));
}

static void cmd_dir(int n)
{
    reply[0] = 1, reply[1] = 0, reply[2] = 0;
    if (n == 0xFFFF) {                                  // up one
        if (folder[0]) {
            char left[256];
            char *slash = strrchr(folder, '/');
            snprintf(left, sizeof left, "%s", slash ? slash + 1 : folder);
            if (slash)
                *slash = 0;
            else
                folder[0] = 0;
            list_folder(folder, &here);
            int back = 0;
            for (int i = 0; i < here.n; i++)
                if (here.e[i].dir && !strcmp(here.e[i].name, left))
                    back = i;
            printf("D  up to /%s\n", folder);
            reply[0] = 0, reply[1] = back & 0xFF, reply[2] = back >> 8;
        }
    } else if (n < here.n && here.e[n].dir && strlen(folder) + strlen(here.e[n].name) + 2 < sizeof folder) {
        if (folder[0])
            strcat(folder, "/");
        strcat(folder, here.e[n].name);
        list_folder(folder, &here);
        printf("D  into /%s\n", folder);
        reply[0] = 0;
    }
    send_reply(3);
}

static void cmd_play(int n)
{
    printf("P  %d\n", n);
    reply[0] = start_tune(folder, &here, n) ? 0 : 1;
    send_reply(1);
}

static void cmd_stop(void)
{
    printf("S  stop\n");
    stop_tune();
    reply[0] = 0;
    send_reply(1);
}

static void cmd_time(void)
{
    uint32_t secs = playing ? vgm_played : 0;
    if (secs > 0xFFFF)
        secs = 0xFFFF;
    reply[0] = playing;
    reply[1] = seq;
    reply[2] = secs & 0xFF;
    reply[3] = secs >> 8;
    send_reply(4);
}

static void cmd_name(void)
{
    int n = put_string(reply, title);
    n += put_string(reply + n, chips);
    uint32_t len = length > 0xFFFF ? 0xFFFF : length;
    reply[n++] = len & 0xFF;
    reply[n++] = len >> 8;
    send_reply(n);
}

static uint8_t command[3];
static int command_len;
static int64_t command_at;

static void received(uint8_t b)
{
    int64_t now = esp_timer_get_time();
    if (command_len && now - command_at > COMMAND_GAP_US) {
        printf("   command 0x%02X wasn't finished: dropped\n", command[0]);
        command_len = 0;
    }
    if (!command_len)
        command_at = now;
    command[command_len++] = b;
    int need = command[0] == 'E' || command[0] == 'D' || command[0] == 'P' ? 3 : 1;
    if (command_len < need)
        return;
    command_len = 0;
    int n = command[1] | command[2] << 8;
    switch (command[0]) {
    case 'H': cmd_hello(); break;
    case 'C': cmd_count(); break;
    case 'E': cmd_entry(n); break;
    case 'D': cmd_dir(n); break;
    case 'P': cmd_play(n); break;
    case 'S': cmd_stop(); break;
    case 'T': cmd_time(); break;
    case 'N': cmd_name(); break;
    case 'B': printf("B  to BASIC\n"); break;  // not a reset: nothing to do, music keeps playing
    default: printf("   unknown command 0x%02X\n", command[0]); break;
    }
}

// ---------------------------------------------------------------- the loader

static const uint8_t *menu;
static size_t menu_len;

static void load_menu_file(void)
{
    menu = menu_start;
    menu_len = menu_end - menu_start;
    FILE *f = sd_ok ? fopen(MENU_FILE, "rb") : NULL;
    if (!f) {
        printf("Menu: built in, %u bytes\n", (unsigned)menu_len);
        return;
    }
    static uint8_t buf[0x4000];     // it runs at 0x8000: 16K is plenty
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (n) {
        menu = buf;
        menu_len = n;
        printf("Menu: %s, %u bytes\n", MENU_FILE, (unsigned)n);
    }
}

static uint32_t resets_done;

// Feeds the menu once the Spectrum is out of reset; again if it is reset part-way.
static void run_loader(void)
{
    for (int tries = 0; tries < 10; tries++) {
        resets_done = mb_resets;
        // Wait for /RESET to stay high for 20 ms (a reset button bounces). The Z80 waits on
        // /WAIT meanwhile, as LOAD is on.
        int64_t high_since = esp_timer_get_time();
        while (esp_timer_get_time() - high_since < 20000) {
            if (mailbox_in_reset())
                high_since = esp_timer_get_time();
            vTaskDelay(1);
        }
        if (mb_resets != resets_done)
            continue;
        int64_t t0 = esp_timer_get_time();
        feed_result r = mailbox_feed(menu, menu_len, MENU_ADDR, MENU_ADDR);
        int ms = (esp_timer_get_time() - t0) / 1000;
        switch (r) {
        case FEED_DONE:
            printf("Loader: menu loaded in %d ms\n", ms);
            return;
        case FEED_NO_LOADER:
            printf("Loader: not taken (BOOT jumper off?): the Spectrum starts its own ROM\n");
            return;
        case FEED_STOPPED:
            printf("Loader: the Spectrum stopped taking bytes part-way\n");
            return;
        case FEED_RESET:
            printf("Loader: reset part-way, again\n");
            break;
        }
    }
}

static void on_reset(void)
{
    if (mb_resets == resets_done)
        return;     // already dealt with (a bounce of the same press)
    printf("Spectrum reset\n");
    stop_tune();
    command_len = 0;
    folder[0] = 0;
    run_loader();
}

// ---------------------------------------------------------------- start

static void card_task(void *arg)
{
    led_init();
    led_set(0, 0, 8);
    mailbox_init(events);
    printf("\nVGM sound card for the ZX Spectrum (protocol version %d)\n", VERSION);
    sd_ok = sd_mount();
    if (!sd_ok)
        led_set(16, 0, 0);
    load_menu_file();
    run_loader();   // LOAD has been on since power-on: the Z80 is waiting for it

    play_queue = xQueueCreate(1, sizeof(play_request));
    started = xSemaphoreCreateBinary();
    idle = xSemaphoreCreateBinary();
    vgm_started = on_started;
    xTaskCreatePinnedToCore(player_task, "player", 8192, NULL, 10, NULL, 1);

    uint32_t stuck = 0;
    for (;;) {
        uint16_t ev;
        if (xQueueReceive(events, &ev, pdMS_TO_TICKS(10)) != pdTRUE) {
            mailbox_poll();     // a byte whose interrupt was missed
            if (mb_resets != resets_done)
                on_reset();
            if (mb_ack_stuck != stuck) {
                stuck = mb_ack_stuck;
                printf("RXF stayed high after ACK (%lu times): check ACK, GPIO 46 to U1 pin 14\n",
                       (unsigned long)stuck);
            }
            continue;
        }
        if (ev == EV_RESET)
            on_reset();
        else if (ev & EV_TUNE_END)
            tune_ended(ev & 0xFF);
        else
            received(ev);
    }
}

void app_main(void)
{
    events = xQueueCreate(256, sizeof(uint16_t));
    xTaskCreatePinnedToCore(card_task, "card", 8192, NULL, 12, NULL, 0);
}
