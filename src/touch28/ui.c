// The touch screen player's UI (LVGL 8.3, 240 x 320 portrait): a file browser for the TF card and
// a player screen (title, game, chips, the disco light, progress, controls, volume). Runs in its
// own task on core 0, below the VGM helper task, so the music always comes first.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "board.h"
#include "touch28.h"

#define PAGE 80 // folder entries shown at once (LVGL keeps a few objects per row in internal RAM)
#define MAX_ENTRIES 2000

#define COL_ACCENT 0x3fa9f5
#define COL_DIM 0x8a96a3
#define COL_FOLDER 0xf5c542 // folder icons
#define COL_TUNE 0x7cc8f8 // tune icons
#define COL_CARD 0xc4a7f5 // the TF card's icon
#define POWER_W 30 // the browser bar's power button, at its right end
#define ICON_X 8 // the browser bar's folder (or TF card) icon
#define NAME_X 32 // and the folder's name

typedef struct {
    char *name;
    bool dir;
} entry;

static char cwd[256] = MOUNT;
static entry *entries; // the folder's subfolders, then its tunes, each sorted
static int n_entries, page;

static lv_obj_t *scr_browse, *scr_play;
static lv_obj_t *path_label, *path_icon, *list, *now_btn, *browse_off;
static lv_obj_t *title_l, *game_l, *system_l, *author_l, *chips_l, *place_l;
static lv_obj_t *orb, *level_arc, *progress, *time_l, *length_l, *play_btn, *play_icon, *filter_l, *vol_slider;
static int volume = 75;
static settings saved; // as last written to NVS
static uint32_t changed_at; // ms of the last change not yet saved (0: none)

static uint32_t ms_now(void) { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS) | 1; }

static void remember(void) { changed_at = ms_now(); }

static bool tune_file(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".vgm") || !strcasecmp(dot, ".vgz") || !strcasecmp(dot, ".sap"));
}

static int by_name(const void *a, const void *b)
{
    const entry *x = a, *y = b;
    if (x->dir != y->dir)
        return x->dir ? -1 : 1;
    return strcasecmp(x->name, y->name);
}

static void free_entries(void)
{
    for (int i = 0; i < n_entries; i++)
        free(entries[i].name);
    n_entries = 0;
}

static void read_folder(void)
{
    free_entries();
    if (!entries)
        entries = heap_caps_malloc(MAX_ENTRIES * sizeof(entry), MALLOC_CAP_SPIRAM);
    DIR *d = opendir(cwd);
    struct dirent *e;
    while (d && (e = readdir(d)) && n_entries < MAX_ENTRIES) {
        if (e->d_name[0] == '.' || !strcasecmp(e->d_name, "System Volume Information"))
            continue;
        bool dir = e->d_type == DT_DIR;
        if (!dir && !tune_file(e->d_name))
            continue;
        entries[n_entries].name = strdup(e->d_name);
        entries[n_entries].dir = dir;
        n_entries++;
    }
    if (d)
        closedir(d);
    qsort(entries, n_entries, sizeof(entry), by_name);
    page = 0;
}

static void show_page(void);
static void grad(lv_obj_t *o, uint32_t top, uint32_t bottom, lv_style_selector_t sel);
static void rim(lv_obj_t *o, lv_opa_t opa, lv_style_selector_t sel);

static void open_folder(const char *name) // NULL: up one level
{
    if (!name) {
        char *slash = strrchr(cwd, '/');
        if (slash && slash != cwd && strcmp(cwd, MOUNT))
            *slash = 0;
    } else if (strlen(cwd) + strlen(name) + 2 < sizeof cwd) {
        strcat(cwd, "/");
        strcat(cwd, name);
    }
    read_folder();
    show_page();
    remember();
}

// A tune tapped: its folder's tunes become the playlist, from this one on.
static void play_entry(int index)
{
    int files = 0, at = 0;
    for (int i = 0; i < n_entries; i++)
        files += !entries[i].dir;
    char **paths = malloc(files * sizeof(char *));
    for (int i = 0, n = 0; i < n_entries; i++) {
        if (entries[i].dir)
            continue;
        if (i == index)
            at = n;
        size_t len = strlen(cwd) + strlen(entries[i].name) + 2;
        paths[n] = malloc(len);
        snprintf(paths[n], len, "%s/%s", cwd, entries[i].name);
        n++;
    }
    player_play(paths, files, at);
    lv_scr_load_anim(scr_play, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}

static void entry_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i == -1)
        open_folder(NULL);
    else if (i == -2) {
        page++;
        show_page();
    } else if (i == -3) {
        page--;
        show_page();
    } else if (entries[i].dir)
        open_folder(entries[i].name);
    else
        play_entry(i);
}

static void add_row(const char *icon, const char *text, int id)
{
    lv_obj_t *b = lv_list_add_btn(list, icon, text);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    grad(b, 0x2c3d5e, 0x1c2a44, LV_STATE_PRESSED);
    rim(b, LV_OPA_10, 0);
    lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_text_color(b, lv_color_hex(0xe8eef4), 0);
    lv_obj_set_style_pad_ver(b, 10, 0);
    lv_obj_t *label = lv_obj_get_child(b, -1);
    if (label && lv_obj_check_type(label, &lv_label_class))
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    // folders yellow and tunes light blue, so they tell apart at a glance
    lv_obj_t *img = lv_obj_get_child(b, 0);
    uint32_t colour = !strcmp(icon, LV_SYMBOL_DIRECTORY) ? COL_FOLDER : !strcmp(icon, LV_SYMBOL_AUDIO) ? COL_TUNE : 0;
    if (colour && img && lv_obj_check_type(img, &lv_img_class))
        lv_obj_set_style_text_color(img, lv_color_hex(colour), 0);
    lv_obj_add_event_cb(b, entry_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)id);
}

static void show_page(void)
{
    // just the folder's own name: a whole path rarely fits on one line
    bool top = !strcmp(cwd, MOUNT);
    const char *shown = !top ? strrchr(cwd, '/') + 1 : sd_label[0] ? sd_label : "TF card";
    // the card itself: an SD card in light purple; a folder: yellow, as in the list
    lv_label_set_text(path_icon, top ? LV_SYMBOL_SD_CARD : LV_SYMBOL_DIRECTORY);
    lv_obj_set_style_text_color(path_icon, lv_color_hex(top ? COL_CARD : COL_FOLDER), 0);
    lv_label_set_text(path_label, shown);
    lv_obj_clean(list);
    if (!sd_ok) {
        add_row(LV_SYMBOL_WARNING, "No TF card (or not FAT32)", -9);
        return;
    }
    if (strcmp(cwd, MOUNT))
        add_row(LV_SYMBOL_UP, "..", -1);
    if (page > 0)
        add_row(LV_SYMBOL_PREV, "Previous", -3);
    int end = (page + 1) * PAGE < n_entries ? (page + 1) * PAGE : n_entries;
    for (int i = page * PAGE; i < end; i++)
        add_row(entries[i].dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_AUDIO, entries[i].name, i);
    if (end < n_entries) {
        char more[40];
        snprintf(more, sizeof more, "More (%d)", n_entries - end);
        add_row(LV_SYMBOL_NEXT, more, -2);
    }
    if (!n_entries)
        add_row(LV_SYMBOL_WARNING, "No tunes here", -9);
    lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
}

// The "3D" look, as on TouchDuino: opaque vertical gradients and thin light rims (no shadows and
// no large see-through areas: both are slow to draw on this chip).
static void grad(lv_obj_t *o, uint32_t top, uint32_t bottom, lv_style_selector_t sel)
{
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, sel);
    lv_obj_set_style_bg_color(o, lv_color_hex(top), sel);
    lv_obj_set_style_bg_grad_color(o, lv_color_hex(bottom), sel);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, sel);
}

static void rim(lv_obj_t *o, lv_opa_t opa, lv_style_selector_t sel)
{
    lv_obj_set_style_border_width(o, 1, sel);
    lv_obj_set_style_border_color(o, lv_color_hex(0xffffff), sel);
    lv_obj_set_style_border_opa(o, opa, sel);
}

static void screen_bg(lv_obj_t *scr) { grad(scr, 0x080d18, 0x1a2740, 0); }

static lv_obj_t *bar(lv_obj_t *scr)
{
    lv_obj_t *b = lv_obj_create(scr);
    lv_obj_set_size(b, 240, 38);
    lv_obj_set_pos(b, 0, 0);
    grad(b, 0x2a3d5e, 0x111a2e, 0); // glass
    rim(b, LV_OPA_30, 0);
    lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_radius(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    return b;
}

static lv_obj_t *small_btn(lv_obj_t *parent, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_height(b, 30);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    grad(b, 0x4a6080, 0x1c2840, 0);
    grad(b, 0x1c2840, 0x30425e, LV_STATE_PRESSED);
    rim(b, LV_OPA_40, 0);
    lv_obj_set_style_pad_hor(b, 8, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

static void to_player(lv_event_t *e) { lv_scr_load_anim(scr_play, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false); }
static void to_browser(lv_event_t *e) { lv_scr_load_anim(scr_browse, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 200, 0, false); }

// The power panel: a tap on the battery (either bar) opens it over the screen, with the battery's
// state, Switch off and Cancel. Switching off is done by power.c, as for a held PWR button.
static lv_obj_t *power_panel;

static void power_panel_close(lv_event_t *e)
{
    if (power_panel) {
        lv_obj_del(power_panel);
        power_panel = NULL;
    }
}

static void power_panel_off(lv_event_t *e)
{
    lv_label_set_text(lv_obj_get_child(lv_event_get_target(e), 0), "Switching off...");
    power_off_request();
}

static void power_panel_open(lv_event_t *e)
{
    if (power_panel)
        return;
    power_panel = lv_obj_create(lv_layer_top()); // opaque, so nothing behind needs blending
    lv_obj_set_size(power_panel, 240, 320);
    lv_obj_set_pos(power_panel, 0, 0);
    screen_bg(power_panel);
    lv_obj_set_style_border_width(power_panel, 0, 0);
    lv_obj_set_style_radius(power_panel, 0, 0);
    lv_obj_set_style_pad_all(power_panel, 0, 0);
    lv_obj_clear_flag(power_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(power_panel);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_label_set_text(title, LV_SYMBOL_POWER " Power");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 28);

    lv_obj_t *state = lv_label_create(power_panel);
    lv_obj_set_style_text_font(state, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(state, lv_color_hex(0xd0dae4), 0);
    lv_obj_set_style_text_align(state, LV_TEXT_ALIGN_CENTER, 0);
    if (!power.battery)
        lv_label_set_text(state, "On USB power");
    else
        lv_label_set_text_fmt(state, "%s %d%%\n%d.%02d V", power.charging ? "Charging," : "Battery", power.percent,
            power.mv / 1000, power.mv % 1000 / 10);
    lv_obj_align(state, LV_ALIGN_TOP_MID, 0, 74);

    lv_obj_t *off = small_btn(power_panel, LV_SYMBOL_POWER "  Switch off", power_panel_off);
    lv_obj_set_size(off, 180, 52);
    grad(off, 0xd05050, 0x7a1e1e, 0);
    grad(off, 0x7a1e1e, 0xa03434, LV_STATE_PRESSED);
    lv_obj_set_style_radius(off, 14, 0);
    lv_obj_set_style_text_font(lv_obj_get_child(off, 0), &lv_font_montserrat_20, 0);
    lv_obj_align(off, LV_ALIGN_TOP_MID, 0, 140);

    lv_obj_t *cancel = small_btn(power_panel, "Cancel", power_panel_close);
    lv_obj_set_size(cancel, 180, 44);
    lv_obj_set_style_radius(cancel, 14, 0);
    lv_obj_align(cancel, LV_ALIGN_TOP_MID, 0, 212);

    lv_obj_t *hint = lv_label_create(power_panel);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(COL_DIM), 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(hint, power.battery ? "Or hold PWR for 2 s.\nHold PWR for 2 s to switch on."
                                          : "On USB it stays dark\nuntil PWR is pressed.");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -16);
}

// The power button at the right end of the browser's bar: opens the power panel (it asks first)
static lv_obj_t *power_btn(lv_obj_t *bar)
{
    lv_obj_t *off = small_btn(bar, LV_SYMBOL_POWER, power_panel_open);
    lv_obj_set_width(off, POWER_W);
    lv_obj_set_style_pad_hor(off, 0, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(off, 0), lv_color_hex(0xff8a8a), 0); // light red
    lv_obj_align(off, LV_ALIGN_RIGHT_MID, -4, 0);
    return off;
}

// The battery in the top bars, drawn: an outline filled to the battery's level and its percentage,
// a lightning bolt through it while it charges, or just a USB plug when there is no battery.
// A tap on it opens the power panel.
typedef struct {
    lv_obj_t *box, *body, *fill, *nub, *bolt, *pct, *usb;
} battery_widget;
static battery_widget batt[2]; // browser, player

static void battery_make(battery_widget *w, lv_obj_t *bar, int x)
{
    w->box = lv_obj_create(bar);
    lv_obj_remove_style_all(w->box);
    lv_obj_set_size(w->box, 58, 16);
    lv_obj_align(w->box, LV_ALIGN_LEFT_MID, x, 0);
    lv_obj_clear_flag(w->box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(w->box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(w->box, 10); // a small target: take taps round it too
    lv_obj_set_style_radius(w->box, 4, 0);
    lv_obj_set_style_bg_color(w->box, lv_color_hex(0xffffff), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(w->box, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_add_event_cb(w->box, power_panel_open, LV_EVENT_CLICKED, NULL);
    w->body = lv_obj_create(w->box);
    lv_obj_remove_style_all(w->body);
    lv_obj_set_size(w->body, 24, 13);
    lv_obj_align(w->body, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_border_width(w->body, 1, 0);
    lv_obj_set_style_border_color(w->body, lv_color_hex(0xd0dae4), 0);
    lv_obj_set_style_radius(w->body, 3, 0);
    lv_obj_set_style_pad_all(w->body, 2, 0);
    lv_obj_clear_flag(w->body, LV_OBJ_FLAG_SCROLLABLE);
    w->fill = lv_obj_create(w->body);
    lv_obj_remove_style_all(w->fill);
    lv_obj_set_style_bg_opa(w->fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(w->fill, 1, 0);
    lv_obj_set_size(w->fill, 0, 7);
    lv_obj_align(w->fill, LV_ALIGN_LEFT_MID, 0, 0);
    w->nub = lv_obj_create(w->box);
    lv_obj_remove_style_all(w->nub);
    lv_obj_set_size(w->nub, 2, 5);
    lv_obj_set_style_bg_opa(w->nub, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(w->nub, lv_color_hex(0xd0dae4), 0);
    lv_obj_align(w->nub, LV_ALIGN_LEFT_MID, 24, 0);
    w->bolt = lv_label_create(w->box);
    lv_obj_set_style_text_font(w->bolt, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(w->bolt, lv_color_hex(0xffffff), 0);
    lv_label_set_text(w->bolt, LV_SYMBOL_CHARGE);
    lv_obj_align(w->bolt, LV_ALIGN_LEFT_MID, 8, 0);
    w->pct = lv_label_create(w->box);
    lv_obj_set_style_text_font(w->pct, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(w->pct, lv_color_hex(COL_DIM), 0);
    lv_obj_align(w->pct, LV_ALIGN_LEFT_MID, 29, 0);
    w->usb = lv_label_create(w->box);
    lv_obj_set_style_text_font(w->usb, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(w->usb, lv_color_hex(0x4cc24c), 0); // green, like the battery's fill while it charges
    lv_label_set_text(w->usb, LV_SYMBOL_USB);
    lv_obj_align(w->usb, LV_ALIGN_LEFT_MID, 0, 0);
}

// The browser's bar: the battery at the right edge (or left of Now while a tune plays), and the
// folder's name up to it
static void layout_browser_bar(void)
{
    lv_obj_t *box = batt[0].box;
    if (!box)
        return;
    lv_obj_update_layout(now_btn);
    lv_obj_update_layout(browse_off);
    int right = (lv_obj_has_flag(now_btn, LV_OBJ_FLAG_HIDDEN) ? lv_obj_get_x(browse_off) : lv_obj_get_x(now_btn)) - 6;
    int x = right - lv_obj_get_width(box);
    lv_obj_align(box, LV_ALIGN_LEFT_MID, x, 0);
    lv_obj_set_width(path_label, x - NAME_X - 6);
}

static void show_battery(void)
{
    static int last = -1;
    int pc = power.percent;
    int state = power.battery ? (power.charging ? 1 : 0) : 2; // 0 battery, 1 charging, 2 USB only
    int key = state << 8 | pc;
    if (key == last)
        return;
    last = key;
    uint32_t colour = state == 1 ? 0x4cc24c : pc <= 12 ? 0xff5050 : pc <= 30 ? 0xf0b030 : 0x8fd18f;
    for (int i = 0; i < 2; i++) {
        battery_widget *w = &batt[i];
        lv_obj_t *battery_parts[] = { w->body, w->nub, w->pct };
        for (int k = 0; k < 3; k++) {
            if (state == 2)
                lv_obj_add_flag(battery_parts[k], LV_OBJ_FLAG_HIDDEN);
            else
                lv_obj_clear_flag(battery_parts[k], LV_OBJ_FLAG_HIDDEN);
        }
        if (state == 2)
            lv_obj_clear_flag(w->usb, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(w->usb, LV_OBJ_FLAG_HIDDEN);
        if (state == 1)
            lv_obj_clear_flag(w->bolt, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(w->bolt, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(w->fill, pc * 18 / 100);
        lv_obj_set_style_bg_color(w->fill, lv_color_hex(colour), 0);
        lv_label_set_text_fmt(w->pct, "%d%%", pc);
        // as wide as what shows, so it can sit against the right edge
        lv_obj_update_layout(w->pct);
        lv_obj_set_width(w->box, state == 2 ? 18 : 29 + lv_obj_get_width(w->pct));
    }
    layout_browser_bar();
}

static void build_browser(void)
{
    scr_browse = lv_obj_create(NULL);
    screen_bg(scr_browse);
    lv_obj_t *b = bar(scr_browse);
    path_icon = lv_label_create(b); // its own label, so it can be yellow as in the list
    lv_label_set_text(path_icon, LV_SYMBOL_DIRECTORY);
    lv_obj_set_style_text_font(path_icon, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(path_icon, lv_color_hex(COL_FOLDER), 0);
    lv_obj_align(path_icon, LV_ALIGN_LEFT_MID, ICON_X, 0);
    path_label = lv_label_create(b);
    lv_obj_set_size(path_label, 112, lv_font_get_line_height(&lv_font_montserrat_16)); // one line
    lv_label_set_long_mode(path_label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(path_label, &lv_font_montserrat_16, 0);
    lv_obj_align(path_label, LV_ALIGN_LEFT_MID, NAME_X, 0);
    browse_off = power_btn(b);
    now_btn = small_btn(b, LV_SYMBOL_AUDIO, to_player); // just the note: room for the folder name
    lv_obj_align(now_btn, LV_ALIGN_RIGHT_MID, -(4 + POWER_W + 4), 0);
    battery_make(&batt[0], b, 120); // placed by layout_browser_bar
    list = lv_list_create(scr_browse);
    lv_obj_set_size(list, 240, 320 - 38);
    lv_obj_set_pos(list, 0, 38);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0); // the screen's gradient shows through
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_radius(list, 0, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_text_font(list, &lv_font_montserrat_16, 0);
}

static lv_obj_t *text_line(lv_obj_t *scr, int y, const lv_font_t *font, uint32_t colour, bool scroll)
{
    lv_obj_t *l = lv_label_create(scr);
    lv_obj_set_width(l, 224);
    lv_obj_set_pos(l, 8, y);
    lv_label_set_long_mode(l, scroll ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, "");
    return l;
}

static void play_pressed(lv_event_t *e)
{
    if (!player_busy)
        player_resume();
    else
        vgm_pause = !vgm_pause;
}

static void prev_pressed(lv_event_t *e) { player_prev(); }

static void next_pressed(lv_event_t *e)
{
    if (now_playing.sap && vgm_songs > 1 && vgm_song < vgm_songs)
        vgm_skip = true; // the next song of this SAP file
    else
        player_next();
}

static void stop_pressed(lv_event_t *e) { player_stop(); }

static void filter_pressed(lv_event_t *e)
{
    int next = (vgm_filter + 1) % 3;
    vgm_filter_req = next;
    if (!player_busy)
        vgm_filter = next; // nothing playing to take it up yet: show it now
}

static void set_volume(int v)
{
    volume = v;
    float f = v / 100.0f;
    vgm_volume = f * f; // about even steps to the ear
    remember();
}

static void volume_changed(lv_event_t *e) { set_volume(lv_slider_get_value(lv_event_get_target(e))); }

// The dome follows its button's pressed state (LVGL doesn't pass states to children)
static void dome_press(lv_event_t *e)
{
    lv_obj_t *dome = lv_event_get_user_data(e);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED)
        lv_obj_add_state(dome, LV_STATE_PRESSED);
    else
        lv_obj_clear_state(dome, LV_STATE_PRESSED);
}

// A round button like a pan-head screw in a bevelled hole: the ring is lit from below (sunk),
// the domed head from above, with a shine near its top. Pressed, it sinks and darkens.
static lv_obj_t *round_btn(lv_obj_t *scr, int x, int size, const char *symbol, lv_event_cb_t cb, lv_obj_t **icon)
{
    bool main = size > 40; // play / pause: blue
    lv_obj_t *b = lv_btn_create(scr);
    lv_obj_set_size(b, size, size);
    lv_obj_set_pos(b, x, 252 + (48 - size) / 2);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    grad(b, 0x05080e, 0x7a8ca6, 0); // the bevelled hole
    rim(b, LV_OPA_20, 0);
    lv_obj_set_style_translate_y(b, 2, LV_STATE_PRESSED);
    lv_obj_t *dome = lv_obj_create(b);
    lv_obj_remove_style_all(dome);
    int d = size - 8;
    lv_obj_set_size(dome, d, d);
    lv_obj_center(dome);
    lv_obj_set_style_radius(dome, LV_RADIUS_CIRCLE, 0);
    grad(dome, main ? 0x9ad8ff : 0x7488a6, main ? 0x1858b0 : 0x18202e, 0);
    grad(dome, main ? 0x5aa8e8 : 0x4a5a74, main ? 0x0c3470 : 0x0c1018, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(dome, 1, 0);
    lv_obj_set_style_border_color(dome, lv_color_hex(0x000000), 0);
    lv_obj_set_style_border_opa(dome, LV_OPA_50, 0);
    lv_obj_clear_flag(dome, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *shine = lv_obj_create(dome); // a soft highlight on the top of the dome
    lv_obj_remove_style_all(shine);
    lv_obj_set_size(shine, d * 6 / 10, d * 3 / 10);
    lv_obj_align(shine, LV_ALIGN_TOP_MID, 0, d / 12);
    lv_obj_set_style_radius(shine, LV_RADIUS_CIRCLE, 0);
    grad(shine, 0xffffff, main ? 0x9ad8ff : 0x7488a6, 0);
    lv_obj_set_style_bg_opa(shine, LV_OPA_50, 0);
    lv_obj_clear_flag(shine, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(b, dome_press, LV_EVENT_PRESSED, dome);
    lv_obj_add_event_cb(b, dome_press, LV_EVENT_RELEASED, dome);
    lv_obj_add_event_cb(b, dome_press, LV_EVENT_PRESS_LOST, dome);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, size > 40 ? &lv_font_montserrat_20 : &lv_font_montserrat_16, 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    if (icon)
        *icon = l;
    return b;
}

static void build_player(void)
{
    scr_play = lv_obj_create(NULL);
    screen_bg(scr_play);
    lv_obj_clear_flag(scr_play, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *b = bar(scr_play);
    lv_obj_t *back = small_btn(b, LV_SYMBOL_LEFT " Files", to_browser);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 4, 0);
    place_l = lv_label_create(b);
    lv_obj_set_style_text_color(place_l, lv_color_hex(COL_DIM), 0);
    lv_obj_align(place_l, LV_ALIGN_LEFT_MID, 76, 0);
    lv_label_set_text(place_l, "");
    lv_obj_t *filter = small_btn(b, "16k", filter_pressed);
    filter_l = lv_obj_get_child(filter, 0);
    lv_obj_align(filter, LV_ALIGN_RIGHT_MID, -4, 0);
    battery_make(&batt[1], b, 132);

    title_l = text_line(scr_play, 42, &lv_font_montserrat_20, 0xffffff, true);
    game_l = text_line(scr_play, 66, &lv_font_montserrat_16, 0xd0dae4, true);
    system_l = text_line(scr_play, 86, &lv_font_montserrat_12, COL_DIM, false);
    author_l = text_line(scr_play, 101, &lv_font_montserrat_14, 0xb8c4d0, true);
    chips_l = text_line(scr_play, 119, &lv_font_montserrat_12, COL_ACCENT, false);

    // the disco light, with the output level round it
    level_arc = lv_arc_create(scr_play);
    lv_obj_set_size(level_arc, 90, 90);
    lv_obj_set_pos(level_arc, 75, 136);
    lv_arc_set_rotation(level_arc, 270);
    lv_arc_set_bg_angles(level_arc, 0, 360);
    lv_arc_set_range(level_arc, 0, 100);
    lv_arc_set_value(level_arc, 0);
    lv_obj_remove_style(level_arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(level_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(level_arc, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_width(level_arc, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(level_arc, lv_color_hex(0x26303a), LV_PART_MAIN);
    lv_obj_set_style_arc_color(level_arc, lv_color_hex(COL_ACCENT), LV_PART_INDICATOR);
    orb = lv_obj_create(scr_play);
    lv_obj_set_size(orb, 66, 66);
    lv_obj_set_pos(orb, 87, 148);
    lv_obj_set_style_radius(orb, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(orb, 2, 0);
    lv_obj_set_style_border_color(orb, lv_color_hex(0x5a6a80), 0);
    lv_obj_set_style_bg_color(orb, lv_color_hex(0), 0);
    lv_obj_set_style_pad_all(orb, 0, 0);
    lv_obj_clear_flag(orb, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *orb_shine = lv_obj_create(orb); // glass: a highlight on its upper half
    lv_obj_remove_style_all(orb_shine);
    lv_obj_set_size(orb_shine, 40, 20);
    lv_obj_align(orb_shine, LV_ALIGN_TOP_MID, 0, 5);
    lv_obj_set_style_radius(orb_shine, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(orb_shine, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(orb_shine, LV_OPA_20, 0);
    lv_obj_clear_flag(orb_shine, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    progress = lv_bar_create(scr_play);
    lv_obj_set_size(progress, 200, 5);
    lv_obj_set_pos(progress, 20, 232);
    lv_bar_set_range(progress, 0, 1000);
    grad(progress, 0x04070d, 0x1c2638, LV_PART_MAIN);
    rim(progress, LV_OPA_20, LV_PART_MAIN);
    grad(progress, 0x8ad8ff, 0x2a62e8, LV_PART_INDICATOR);
    time_l = lv_label_create(scr_play);
    lv_obj_set_style_text_font(time_l, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(time_l, lv_color_hex(COL_DIM), 0);
    lv_obj_set_pos(time_l, 20, 238);
    lv_label_set_text(time_l, "0:00");
    length_l = lv_label_create(scr_play);
    lv_obj_set_style_text_font(length_l, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(length_l, lv_color_hex(COL_DIM), 0);
    lv_obj_set_width(length_l, 80);
    lv_obj_set_style_text_align(length_l, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(length_l, 140, 238);
    lv_label_set_text(length_l, "");

    round_btn(scr_play, 14, 36, LV_SYMBOL_STOP, stop_pressed, NULL);
    round_btn(scr_play, 62, 40, LV_SYMBOL_PREV, prev_pressed, NULL);
    play_btn = round_btn(scr_play, 112, 48, LV_SYMBOL_PAUSE, play_pressed, &play_icon);
    round_btn(scr_play, 174, 40, LV_SYMBOL_NEXT, next_pressed, NULL);

    // volume: a slim slider along the bottom
    lv_obj_t *vol_icon = lv_label_create(scr_play);
    lv_label_set_text(vol_icon, LV_SYMBOL_VOLUME_MAX);
    lv_obj_set_style_text_color(vol_icon, lv_color_hex(COL_DIM), 0);
    lv_obj_set_pos(vol_icon, 8, 302);
    vol_slider = lv_slider_create(scr_play);
    lv_obj_set_size(vol_slider, 186, 6);
    lv_obj_set_pos(vol_slider, 40, 309);
    lv_slider_set_range(vol_slider, 0, 100);
    lv_slider_set_value(vol_slider, volume, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(vol_slider, 12);
    grad(vol_slider, 0x04070d, 0x1c2638, LV_PART_MAIN);
    rim(vol_slider, LV_OPA_20, LV_PART_MAIN);
    grad(vol_slider, 0x8ad8ff, 0x2a62e8, LV_PART_INDICATOR);
    grad(vol_slider, 0xffffff, 0x8a9ab0, LV_PART_KNOB); // a small domed knob
    rim(vol_slider, LV_OPA_50, LV_PART_KNOB);
    lv_obj_set_style_border_color(vol_slider, lv_color_hex(0x000000), LV_PART_KNOB);
    lv_obj_set_style_pad_all(vol_slider, 4, LV_PART_KNOB);
    lv_obj_add_event_cb(vol_slider, volume_changed, LV_EVENT_VALUE_CHANGED, NULL);
}

// Write what differs from the stored settings
void ui_save_now(void)
{
    changed_at = 0;
    settings now = { .volume = volume, .filter = vgm_filter };
    strcpy(now.folder, cwd);
    if (now.volume != saved.volume || now.filter != saved.filter || strcmp(now.folder, saved.folder)) {
        settings_save(&now);
        saved = now;
    }
}

static void mmss(char *to, size_t len, uint32_t s) { snprintf(to, len, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60)); }

// Every 40 ms: the now playing screen follows the player.
static void refresh(lv_timer_t *t)
{
    static uint32_t seen = ~0u;
    static int last_level;
    static int last_filter = -1;
    show_battery();
    if (vgm_filter != last_filter) {
        if (last_filter >= 0)
            remember();
        last_filter = vgm_filter;
    }
    // save 3 s after the last change, and only what differs
    if (changed_at && ms_now() - changed_at > 3000)
        ui_save_now();
    if (now_serial != seen) {
        seen = now_serial;
        player_lock();
        now_info in = now_playing;
        player_unlock();
        lv_label_set_text(title_l, in.loading ? "Loading..." : in.failed ? "Can't play this file" : in.title);
        lv_label_set_text(game_l, in.game);
        lv_label_set_text(system_l, in.system);
        lv_label_set_text(author_l, in.author);
        lv_label_set_text(chips_l, in.chips);
        int count, at = player_index(&count);
        char place[24] = "";
        if (at >= 0)
            snprintf(place, sizeof place, "%d / %d", at + 1, count);
        lv_label_set_text(place_l, place);
        if (player_busy && lv_obj_has_flag(now_btn, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_clear_flag(now_btn, LV_OBJ_FLAG_HIDDEN);
            layout_browser_bar();
        }
    }
    // time, length (SAP: this song's, and which song)
    char a[16], b[32];
    uint32_t len = now_playing.sap && vgm_songs ? vgm_length : now_playing.length;
    mmss(a, sizeof a, player_busy ? vgm_played : 0);
    lv_label_set_text(time_l, a);
    if (now_playing.sap && vgm_songs > 1) {
        char l[16];
        mmss(l, sizeof l, len);
        snprintf(b, sizeof b, "%d/%d  %s", vgm_song, vgm_songs, l);
    } else
        mmss(b, sizeof b, len);
    lv_label_set_text(length_l, len || vgm_songs > 1 ? b : "");
    lv_bar_set_value(progress, len ? (int)(vgm_played * 1000 / len > 1000 ? 1000 : vgm_played * 1000 / len) : 0, LV_ANIM_OFF);
    lv_label_set_text(play_icon, player_busy && !vgm_pause ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    static const char *filters[] = { "Off", "16k", "10k" };
    lv_label_set_text(filter_l, filters[vgm_filter >= 0 && vgm_filter < 3 ? vgm_filter : 1]);
    // the disco light (colours 0 to ~63 each) and the level, which falls back gently
    uint32_t c = player_busy && !vgm_pause ? disco_rgb : 0;
    int r = (c >> 16 & 0xff) * 4, g = (c >> 8 & 0xff) * 4, bl = (c & 0xff) * 4;
    lv_obj_set_style_bg_color(orb, lv_color_make(r > 255 ? 255 : r, g > 255 ? 255 : g, bl > 255 ? 255 : bl), 0);
    int level = player_busy && !vgm_pause ? vgm_level * 100 / 20000 : 0;
    if (level > 100)
        level = 100;
    last_level = level > last_level ? level : last_level - 4 > level ? last_level - 4 : level;
    lv_arc_set_value(level_arc, last_level);
}

static void ui_task(void *arg)
{
    saved.volume = volume;
    saved.filter = vgm_filter;
    strcpy(saved.folder, cwd);
    settings_load(&saved);
    volume = saved.volume;
    vgm_filter = saved.filter; // shown at once; the player takes it up with its first tune
    vgm_filter_req = saved.filter;
    build_browser();
    build_player();
    lv_obj_add_flag(now_btn, LV_OBJ_FLAG_HIDDEN);
    set_volume(volume);
    if (sd_ok) {
        // back in the last folder, if it is still there
        struct stat st;
        if (!strncmp(saved.folder, MOUNT "/", strlen(MOUNT) + 1) && !stat(saved.folder, &st) && S_ISDIR(st.st_mode))
            strcpy(cwd, saved.folder);
        read_folder();
    }
    show_page();
    lv_scr_load(scr_browse);
    lv_timer_create(refresh, 40, NULL);
    lv_timer_handler();
    display_backlight(80);
    for (;;) {
        lv_timer_handler();
        // an 's' on the console: a screenshot (boards/touch28/screenshot.py)
        char c;
        if (read(STDIN_FILENO, &c, 1) == 1 && c == 's')
            display_screenshot();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void ui_start(void) { xTaskCreatePinnedToCore(ui_task, "ui", 8192, NULL, 3, NULL, 0); }
