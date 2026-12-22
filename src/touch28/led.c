// The touch screen player has no RGB LED (GPIO 48 is the DAC's BCK here): the shared player's
// LED colour (the disco light, the filter colour) is kept for the screen to show instead (ui.c).
#include "board.h"
#include "touch28.h"

volatile uint32_t disco_rgb;

void led_init(void) {}

void led_set(uint8_t r, uint8_t g, uint8_t b) { disco_rgb = (uint32_t)r << 16 | g << 8 | b; }
