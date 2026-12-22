// Stage 1 mailbox test (boards/spectrum/breadboard.md): receives the bytes the Spectrum writes to port
// 0x3F and reports them on the serial monitor. The Spectrum side is boards/spectrum/z80/mailbox_test.asm.
//
// One task on core 1 does nothing but the handshake: wait for RXF, read D0-D7, raise ACK until
// RXF goes low, drop ACK. The bytes go through a ring buffer to a task on core 0 that prints them:
// short runs (key presses) byte by byte, long runs (the burst test) as a count, a rate and the
// number of bytes out of sequence (the burst sends 0, 1, ..., 255, 0, 1, ...).
#include <stdio.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "soc/gpio_reg.h"
#include "esp_timer.h"
#include "board.h"
#include "card.h"

#define RING_SIZE 32768            // a power of two
#define RUN_GAP_US 200000          // a pause this long ends a run
#define ACK_TIMEOUT 1000000        // polls (a few ms) to wait for RXF to clear after ACK

static uint8_t ring[RING_SIZE];
static volatile uint32_t ring_head, ring_tail;  // head written by core 1, tail by core 0
static volatile uint32_t lost;                  // bytes dropped because the ring was full
static volatile uint32_t ack_stuck;             // times RXF stayed high after ACK
static volatile uint32_t resets;                // Spectrum resets seen
static volatile uint32_t last_us, run_start_us; // time of the last byte, and of a run's first

static inline uint8_t read_byte(uint32_t in)
{
    return ((in >> PIN_D0) & 0x0F) | (((in >> PIN_D4) & 0x0F) << 4);
}

static void rx_task(void *arg)
{
    bool in_reset = false;
    for (;;) {
        uint32_t in = REG_READ(GPIO_IN_REG);
        bool rst = !(in & BIT(PIN_RESET));
        if (rst != in_reset) {
            in_reset = rst;
            if (rst)
                resets++;
        }
        if (!(in & BIT(PIN_RXF)))
            continue;

        // RXF only rises once the write has ended, so U3 holds the byte: read it again now
        uint8_t b = read_byte(REG_READ(GPIO_IN_REG));
        uint32_t now = (uint32_t)esp_timer_get_time();
        if (now - last_us > RUN_GAP_US)
            run_start_us = now;
        last_us = now;
        uint32_t h = ring_head;
        if (h - ring_tail < RING_SIZE) {
            ring[h & (RING_SIZE - 1)] = b;
            ring_head = h + 1;
        } else {
            lost++;
        }

        REG_WRITE(GPIO_OUT1_W1TS_REG, BIT(PIN_ACK - 32));
        uint32_t n = 0;
        while ((REG_READ(GPIO_IN_REG) & BIT(PIN_RXF)) && ++n < ACK_TIMEOUT)
            ;
        if (n >= ACK_TIMEOUT)
            ack_stuck++;
        REG_WRITE(GPIO_OUT1_W1TC_REG, BIT(PIN_ACK - 32));
    }
}

static void print_byte(uint8_t b)
{
    if (b >= 32 && b < 127)
        printf("  0x%02X  %3u  '%c'\n", b, b, b);
    else
        printf("  0x%02X  %3u\n", b, b);
}

static void pins(void)
{
    printf("RXF %d  FULL %d  /RESET %d\n", gpio_get_level(PIN_RXF), gpio_get_level(PIN_FULL),
           gpio_get_level(PIN_RESET));
}

void app_main(void)
{
    led_init();
    led_set(0, 0, 8);

    gpio_config_t inputs = {
        .pin_bit_mask = BIT64(PIN_D0) | BIT64(PIN_D0 + 1) | BIT64(PIN_D0 + 2) | BIT64(PIN_D0 + 3) |
                        BIT64(PIN_D4) | BIT64(PIN_D4 + 1) | BIT64(PIN_D4 + 2) | BIT64(PIN_D4 + 3) |
                        BIT64(PIN_RXF) | BIT64(PIN_FULL) | BIT64(PIN_RESET),
        .mode = GPIO_MODE_INPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&inputs));
    gpio_set_level(PIN_ACK, 0);
    gpio_config_t ack = { .pin_bit_mask = BIT64(PIN_ACK), .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&ack));
    gpio_set_level(PIN_ACK, 0);

    printf("\nVGM sound card, Spectrum stage 1: mailbox test\n");
    printf("Waiting for OUT (0x3F),A from the Spectrum.\n");
    pins();

    xTaskCreatePinnedToCore(rx_task, "rx", 4096, NULL, configMAX_PRIORITIES - 1, NULL, 1);

    uint32_t seen_resets = 0, seen_stuck = 0, seen_lost = 0;
    bool in_run = false;
    uint32_t run_n = 0, run_bad = 0, run_shown = 0;
    uint8_t prev = 0;
    int64_t idle_since = esp_timer_get_time(), next_progress = 0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        int64_t now = esp_timer_get_time();

        if (resets != seen_resets) {
            seen_resets = resets;
            printf("Spectrum reset\n");
        }
        if (ack_stuck != seen_stuck) {
            seen_stuck = ack_stuck;
            printf("RXF stayed high after ACK (%lu times): check ACK, GPIO 46 to U1 pin 14\n",
                   (unsigned long)seen_stuck);
            led_set(16, 0, 0);
        }
        if (lost != seen_lost) {
            seen_lost = lost;
            printf("Ring buffer full: %lu bytes lost\n", (unsigned long)seen_lost);
        }

        // Take the bytes waiting in the ring
        uint32_t t = ring_tail, h = ring_head;
        for (; t != h; t++) {
            uint8_t b = ring[t & (RING_SIZE - 1)];
            if (!in_run) {
                in_run = true;
                run_n = run_bad = run_shown = 0;
                next_progress = now + 1000000;
                led_set(0, 16, 0);
            } else if (b != (uint8_t)(prev + 1)) {
                run_bad++;
            }
            prev = b;
            run_n++;
            if (run_shown < 16) {       // the first bytes of a run are shown one by one
                print_byte(b);
                run_shown++;
            }
        }
        ring_tail = t;

        if (in_run && now >= next_progress) {
            printf("  ... %lu bytes so far\n", (unsigned long)run_n);
            next_progress = now + 1000000;
        }
        if (in_run && (uint32_t)now - last_us > RUN_GAP_US && ring_tail == ring_head) {
            in_run = false;
            if (run_n > run_shown) {
                uint32_t us = last_us - run_start_us;
                printf("Run of %lu bytes in %lu ms", (unsigned long)run_n,
                       (unsigned long)(us / 1000));
                if (us > 0)
                    printf(" (%llu bytes/s)", (unsigned long long)run_n * 1000000ULL / us);
                printf(", %lu out of sequence\n", (unsigned long)run_bad);
            }
            led_set(0, 0, 8);
            idle_since = now;
        }
        if (!in_run && now - idle_since > 10000000) {   // a sign of life every 10 s
            printf("Idle: ");
            pins();
            idle_since = now;
        }
    }
}
