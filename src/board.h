// Pins and shared helpers for the VGM sound card (ESP32-S3 DevKitC-1 N16R8 clone).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LED_GPIO 48 // WS2812 RGB LED

#define I2S_BCK 4 // PCM5102 BCK
#define I2S_LCK 5 // PCM5102 LCK / LRCK
#define I2S_DIN 6 // PCM5102 DIN

#define SD_CS 10
#define SD_MOSI 11
#define SD_SCK 12
#define SD_MISO 13

void led_init(void);
void led_set(uint8_t r, uint8_t g, uint8_t b);

void tone_start(void); // 440 Hz test tone: left, right, both

// Reads a .vgm or .vgz file into PSRAM, unpacked. Returns NULL on failure; free() the result.
uint8_t *vgm_load(const char *path, size_t *size);

// Plays a VGM file's YM2151 part through the DAC, repeating its loop `loops` times. Returns false on an error.
bool vgm_play(const uint8_t *vgm, size_t size, int loops);
