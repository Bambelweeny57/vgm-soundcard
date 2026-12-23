// The touch screen player (Waveshare ESP32-S3-Touch-LCD-2.8): what its parts share.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MOUNT "/sd"

// display.c: the screen, touch panel and LVGL (call LVGL from the UI task only)
void display_init(void);
void display_backlight(int percent);
void display_screenshot(void); // the screen on the console (an 's' sent to the console asks for one)

// main.c: the player task (core 1). The UI hands it a playlist (a folder's tunes) and an index;
// it plays on through the list, then stops.
typedef struct {
    char file[96];   // file name
    char title[96];  // GD3 track name, or the SAP NAME
    char game[96];   // GD3 game, or the SAP AUTHOR
    char system[96]; // GD3 system (and date), or the SAP DATE
    char author[96]; // GD3 author
    char chips[80];  // from vgm_started
    uint32_t length; // seconds (VGM: the tune with its loop once; SAP: vgm_length per song)
    bool sap;
    bool loading;    // reading / unpacking the file
    bool failed;     // couldn't be played
} now_info;
extern now_info now_playing; // read it while holding player_lock()
extern volatile uint32_t now_serial; // changes whenever now_playing does
extern volatile bool player_busy;   // a tune is loading or playing
void player_lock(void);
void player_unlock(void);
void player_play(char **paths, int count, int index); // takes the list (malloc'd strings)
void player_stop(void);
void player_prev(void); // the start of this tune, or the previous one if near its start
void player_next(void);
void player_resume(void); // after a stop: the same tune again
int player_index(int *count); // the tune's place in its list (-1 if none)

// led.c: the shared player's "RGB LED" (the disco light and the filter colour), drawn on screen
extern volatile uint32_t disco_rgb; // 0xRRGGBB, each 0 to about 63

extern bool sd_ok; // the TF card mounted
extern char sd_label[12]; // its volume name ("VGM"), or empty

// settings.c: what is remembered over a power-off (NVS)
typedef struct {
    int volume; // the slider, 0-100
    int filter; // 0 off, 1 16 kHz, 2 10 kHz
    char folder[256]; // the browser's folder
} settings;
void settings_load(settings *s); // leaves what isn't stored yet as it is
void settings_save(const settings *s);

// ui.c: the file browser and the player screen; runs the UI task (core 0) and returns
void ui_start(void);
void ui_save_now(void); // write the settings at once (before switching off)

// power.c: the battery level, USB power and charging, the PWR button (hold 2 s: off)
typedef struct {
    int mv; // the battery's voltage (smoothed)
    int percent;
    bool usb; // a PC on the USB port, or the battery voltage rising (a charger)
    bool battery; // show the battery (false: no LiPo, or a full one on USB: show USB)
    bool charging; // USB, and the battery not full yet
} power_info;
extern volatile power_info power;
void power_init(void);
void power_off_request(void); // switch off as a held PWR button does (the screen's power panel)
