// The Spectrum card's ESP32-S3 pins (boards/spectrum/README.md, "ESP32 pins").
// These are not the breadboard player's pins (src/board.h): the DAC and SD card move on the card.
#pragma once

// Spectrum to card: the byte in U3 (74HCT573), through U5/U6 (74HC4050)
#define PIN_D0      4   // D0-D3 on GPIO 4-7, D4-D7 on GPIO 15-18
#define PIN_D4      15
#define PIN_RXF     8   // in:  a byte is waiting in U3 (U1 GAL)
#define PIN_ACK     46  // out: byte taken, clears RXF (10k pull-down: it's a strapping pin)
#define PIN_RESET   10  // in:  the Spectrum's /RESET (low = reset)

// Card to Spectrum (stage 2): the reply shift register U4 (74HCT595)
#define PIN_FULL    9   // in:  a reply is waiting (U2 GAL); wired to GND in stage 1
#define PIN_SER     3
#define PIN_TXSET   11
#define PIN_LOAD    12
#define PIN_RCLK    13
#define PIN_SRCLK   14

// DAC and SD card on the card
#define PIN_I2S_BCK 1
#define PIN_I2S_DIN 2
#define PIN_I2S_LCK 42
#define PIN_SD_CLK  41
#define PIN_SD_MISO 40
#define PIN_SD_CS   39
#define PIN_SD_MOSI 38

// The same, as the player (src/vgmplay.cpp) names them
#define I2S_BCK     PIN_I2S_BCK
#define I2S_LCK     PIN_I2S_LCK
#define I2S_DIN     PIN_I2S_DIN
