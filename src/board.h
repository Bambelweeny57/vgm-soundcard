// Pins and shared helpers for the VGM sound card (ESP32-S3 DevKitC-1 N16R8 clone).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LED_GPIO 48 // WS2812 RGB LED

#ifdef CARD_PINS // a card's own pins (I2S_BCK, I2S_LCK, I2S_DIN), named by its src/<card>/card.cmake
#include CARD_PINS
#else // the standalone player on the breadboard
#define I2S_BCK 4 // PCM5102 BCK
#define I2S_LCK 5 // PCM5102 LCK / LRCK
#define I2S_DIN 6 // PCM5102 DIN

#define SD_CS 10
#define SD_MOSI 11
#define SD_SCK 12
#define SD_MISO 13
#endif

void led_init(void);
void led_set(uint8_t r, uint8_t g, uint8_t b);

void tone_start(void); // 440 Hz test tone: left, right, both

// Reads a .vgm or .vgz file into PSRAM, unpacked. Returns NULL on failure; free() the result.
uint8_t *vgm_load(const char *path, size_t *size);
// Reads any file into PSRAM as it is. Returns NULL on failure; free() the result.
uint8_t *file_load(const char *path, size_t *size);

// Plays a VGM file's YM2151 part through the DAC, repeating its loop `loops` times. Returns false on an error.
bool vgm_play(const uint8_t *vgm, size_t size, int loops);

// Plays every song of an Atari SAP file (POKEY music, src/sap.h) in turn. Returns false on an error.
bool sap_play(const uint8_t *sap, size_t size);

// led_disco = true: while a tune plays the RGB LED follows the music (the standalone player sets it;
// a filter change still shows its colour, for a second).
extern bool led_disco;

// For a card driven by another computer (the standalone player leaves these alone):
// vgm_stop = true makes vgm_play return within a buffer (about 4 ms); vgm_played is the seconds
// played so far; vgm_started, if set, is called once the tune has started (ok, and its chips,
// e.g. "YM2151 + SegaPCM") or has failed to (ok false).
extern volatile bool vgm_stop;
extern volatile uint32_t vgm_played;
extern void (*vgm_started)(bool ok, const char *chips);

// For a player with its own controls (the touch screen player, src/touch28/; the others leave
// these alone): vgm_pause holds the tune (silence) until cleared; vgm_skip = true ends the tune, or
// the SAP song, as holding BOOT does, and is cleared; vgm_volume (0 to 1) scales the output;
// vgm_filter_req picks a filter (0 off, 1 16 kHz, 2 10 kHz) and goes back to -1, vgm_filter is the
// one in use; for SAP files vgm_song (from 1) of vgm_songs, each vgm_length seconds (with its fade;
// sap_play also calls vgm_started); vgm_level is the last buffer's peak (0 to 32767).
extern volatile bool vgm_pause, vgm_skip;
extern volatile float vgm_volume;
extern volatile int vgm_filter_req, vgm_filter;
extern volatile int vgm_song, vgm_songs;
extern volatile uint32_t vgm_length;
extern volatile int32_t vgm_level;
