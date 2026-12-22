// Pins of the Waveshare ESP32-S3-Touch-LCD-2.8 (ESP32-S3R8, 16 MB flash, 8 MB octal PSRAM), from
// Waveshare's demo (ESP32-S3-Touch-LCD-2.8-Test, 2024). Included by board.h for VGM_CARD=touch28.
#pragma once

// PCM5101 DAC (its own clock: no MCLK), then an amplifier with a volume knob and the speaker header
#define I2S_BCK 48
#define I2S_LCK 38
#define I2S_DIN 47

// ST7789T3 display, 240 x 320, SPI (write only)
#define LCD_MOSI 45
#define LCD_SCLK 40
#define LCD_CS 42
#define LCD_DC 41
#define LCD_RST 39
#define LCD_BACKLIGHT 5 // PWM, high = on

// CST328 touch controller, I2C address 0x1A, 16-bit register addresses
#define TOUCH_SDA 1
#define TOUCH_SCL 3
#define TOUCH_INT 4
#define TOUCH_RST 2

// TF card, SDMMC in 1-bit mode (D3 on GPIO 21 is held high: SD mode, not SPI)
#define SD_CLK 14
#define SD_CMD 17
#define SD_D0 16
#define SD_D3 21

// Battery power: the PWR button (input) and the latch that keeps the battery connected
#define PWR_KEY 6
#define PWR_HOLD 7
