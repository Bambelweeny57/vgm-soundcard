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
