// The card's side of the mailbox: see mailbox.h, and boards/spectrum/README.md for the logic.
//
// Spectrum to card: OUT (0x3F) latches the byte in U3 and U1 raises RXF. An interrupt on RXF
// reads D0-D7, raises ACK (which clears RXF at once) and drops it again.
// Card to Spectrum: the byte is shifted into U4 (D7 first: QA is D0), latched with RCLK while
// FULL is low, then a rise of TXSET sets TXF (FULL goes high). The Spectrum's read of port 0x3F,
// or in the loader its read of the ROM area, takes the byte; FULL falls once the read has ended.
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "soc/gpio_reg.h"
#include "esp_cpu.h"
#include "esp_attr.h"
#include "card.h"
#include "mailbox.h"

#define CYCLES_PER_US 240
#define ACK_SPIN_US 20      // RXF clears within a few ns of ACK; this is only a safety limit
#define FIRST_TAKE_MS 150   // the loader's first byte: no take by then means no BOOT jumper
#define FEED_TAKE_US 2000   // after that the Z80 takes each byte within a microsecond or so
#define FEED_CHUNK 256      // fed bytes per stretch with interrupts off

volatile uint32_t mb_resets, mb_ack_stuck;
static QueueHandle_t queue;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

#define IN() REG_READ(GPIO_IN_REG)
#define HI(pin) REG_WRITE(GPIO_OUT_W1TS_REG, BIT(pin))
#define LO(pin) REG_WRITE(GPIO_OUT_W1TC_REG, BIT(pin))
#define FULL() (IN() & BIT(PIN_FULL))
#define IN_RESET() (!(IN() & BIT(PIN_RESET)))

bool mailbox_in_reset(void) { return IN_RESET(); }

// Reads the byte in U3 and acknowledges it. Called with interrupts off.
static bool IRAM_ATTR take_byte(BaseType_t *woken)
{
    uint32_t in = IN();
    if (!(in & BIT(PIN_RXF)))
        return false;
    uint16_t ev = ((in >> PIN_D0) & 0x0F) | (((in >> PIN_D4) & 0x0F) << 4);
    REG_WRITE(GPIO_OUT1_W1TS_REG, BIT(PIN_ACK - 32));
    uint32_t t0 = esp_cpu_get_cycle_count();
    while (IN() & BIT(PIN_RXF))
        if (esp_cpu_get_cycle_count() - t0 > ACK_SPIN_US * CYCLES_PER_US) {
            mb_ack_stuck++;
            break;
        }
    REG_WRITE(GPIO_OUT1_W1TC_REG, BIT(PIN_ACK - 32));
    xQueueSendFromISR(queue, &ev, woken);
    return true;
}

static void IRAM_ATTR rxf_isr(void *arg)
{
    BaseType_t woken = pdFALSE;
    take_byte(&woken);
    if (woken)
        portYIELD_FROM_ISR();
}

// A reset: turn LOAD on at once, while /RESET is still low, so the Z80 waits for the loader
// instead of starting the ROM.
static void IRAM_ATTR reset_isr(void *arg)
{
    HI(PIN_LOAD);
    mb_resets++;
    uint16_t ev = EV_RESET;
    BaseType_t woken = pdFALSE;
    xQueueSendFromISR(queue, &ev, &woken);
    if (woken)
        portYIELD_FROM_ISR();
}

void mailbox_poll(void)
{
    BaseType_t woken = pdFALSE;
    taskENTER_CRITICAL(&mux);
    take_byte(&woken);
    taskEXIT_CRITICAL(&mux);
}

void mailbox_init(QueueHandle_t events)
{
    queue = events;
    gpio_config_t in = {
        .pin_bit_mask = BIT64(PIN_D0) | BIT64(PIN_D0 + 1) | BIT64(PIN_D0 + 2) | BIT64(PIN_D0 + 3) |
                        BIT64(PIN_D4) | BIT64(PIN_D4 + 1) | BIT64(PIN_D4 + 2) | BIT64(PIN_D4 + 3) |
                        BIT64(PIN_FULL),
        .mode = GPIO_MODE_INPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&in));
    gpio_config_t rxf = { .pin_bit_mask = BIT64(PIN_RXF), .mode = GPIO_MODE_INPUT, .intr_type = GPIO_INTR_POSEDGE };
    ESP_ERROR_CHECK(gpio_config(&rxf));
    gpio_config_t rst = { .pin_bit_mask = BIT64(PIN_RESET), .mode = GPIO_MODE_INPUT, .intr_type = GPIO_INTR_NEGEDGE };
    ESP_ERROR_CHECK(gpio_config(&rst));

    // Outputs: set the level before driving the pin, so nothing glitches. LOAD stays on (its
    // pull-up has had it on since power-on) for the first feed.
    static const int low[] = { PIN_ACK, PIN_SER, PIN_TXSET, PIN_RCLK, PIN_SRCLK };
    for (int i = 0; i < sizeof low / sizeof low[0]; i++)
        gpio_set_level(low[i], 0);
    gpio_set_level(PIN_LOAD, 1);
    gpio_config_t out = {
        .pin_bit_mask = BIT64(PIN_ACK) | BIT64(PIN_SER) | BIT64(PIN_TXSET) | BIT64(PIN_RCLK) |
                        BIT64(PIN_SRCLK) | BIT64(PIN_LOAD),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&out));

    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_RXF, rxf_isr, NULL));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_RESET, reset_isr, NULL));
}

// Shifts a byte into U4's shift register (not yet onto its outputs: that's RCLK).
static inline void IRAM_ATTR shift(uint8_t b)
{
    for (int i = 7; i >= 0; i--) {
        if (b >> i & 1)
            HI(PIN_SER);
        else
            LO(PIN_SER);
        HI(PIN_SRCLK);
        LO(PIN_SRCLK);
    }
}

// Puts the shifted byte on U4's outputs and sets TXF. FULL must be low.
static inline bool IRAM_ATTR offer(void)
{
    HI(PIN_RCLK);
    LO(PIN_RCLK);
    HI(PIN_TXSET);
    uint32_t t0 = esp_cpu_get_cycle_count();
    while (!FULL())                             // TXF follows TXSET at once
        if (esp_cpu_get_cycle_count() - t0 > 10 * CYCLES_PER_US) {
            LO(PIN_TXSET);
            return false;                       // FULL doesn't work, or the Spectrum is in reset
        }
    LO(PIN_TXSET);                              // each rise counts once: low again, ready for the next
    return true;
}

bool mailbox_send(const uint8_t *data, size_t len, int timeout_ms)
{
    uint32_t resets = mb_resets;
    for (size_t i = 0; i < len; i++) {
        shift(data[i]);
        // Wait for the Spectrum to read the byte before: it usually does within a few
        // microseconds (it's in its receive loop), so spin a little before sleeping.
        uint32_t t0 = esp_cpu_get_cycle_count();
        TickType_t start = xTaskGetTickCount();
        while (FULL()) {
            if (mb_resets != resets)
                return false;
            if (esp_cpu_get_cycle_count() - t0 < 200 * CYCLES_PER_US)
                continue;
            if (xTaskGetTickCount() - start > pdMS_TO_TICKS(timeout_ms))
                return false;
            vTaskDelay(1);
        }
        if (!offer())
            return false;
    }
    return true;
}

// The loader's instruction stream: DI, LD HL,addr, then LD (HL),n / INC HL for each byte, with a
// JP 0000 whenever the Z80's PC (which climbs through the ROM area as it reads) gets near 0x4000,
// and JP entry last.
typedef struct {
    const uint8_t *prog;
    size_t len, pos;    // pos: the next program byte
    uint16_t addr, entry, pc;
    enum { START, SET_HL, BYTES, DONE } state;
    uint8_t buf[3];
    int n, at;          // bytes in buf, and the next one to feed
} feeder;

static void put(feeder *f, uint8_t a, uint8_t b, uint8_t c, int n)
{
    f->buf[0] = a, f->buf[1] = b, f->buf[2] = c;
    f->n = n;
    f->at = 0;
    f->pc += n;
}

static void next_instruction(feeder *f)
{
    switch (f->state) {
    case START:
        put(f, 0xF3, 0, 0, 1);                                  // DI
        f->state = SET_HL;
        break;
    case SET_HL:
        put(f, 0x21, f->addr & 0xFF, f->addr >> 8, 3);          // LD HL,addr
        f->state = BYTES;
        break;
    case BYTES:
        if (f->pc + 3 + 3 > 0x4000) {                           // keep room for this JP
            put(f, 0xC3, 0, 0, 3);                              // JP 0000
            f->pc = 0;
        } else if (f->pos < f->len) {
            put(f, 0x36, f->prog[f->pos++], 0x23, 3);           // LD (HL),n / INC HL
        } else {
            put(f, 0xC3, f->entry & 0xFF, f->entry >> 8, 3);    // JP entry
            f->state = DONE;
        }
        break;
    case DONE:
        break;
    }
}

feed_result mailbox_feed(const uint8_t *prog, size_t len, uint16_t addr, uint16_t entry)
{
    feeder f = { .prog = prog, .len = len, .addr = addr, .entry = entry, .state = START };
    feed_result result = FEED_DONE;
    uint32_t fed = 0;
    bool last = false;

    // TXF was cleared by the reset; the Z80 waits on /WAIT for its first fetch
    while (!last && result == FEED_DONE) {
        // A stretch with interrupts off on this core: once the first RAM byte is written the
        // feed mustn't pause for long, because the Z80 doesn't refresh the DRAM while it waits.
        taskENTER_CRITICAL(&mux);
        for (int k = 0; k < FEED_CHUNK && !last; k++) {
            if (f.at == f.n)
                next_instruction(&f);
            shift(f.buf[f.at++]);
            last = f.state == DONE && f.at == f.n;
            // Wait for the byte before to be taken. The first one tells whether the loader is
            // there at all: with the BOOT jumper off nothing reads U4.
            uint32_t limit = (fed <= 1 ? FIRST_TAKE_MS * 1000 : FEED_TAKE_US) * CYCLES_PER_US;
            uint32_t t0 = esp_cpu_get_cycle_count();
            while (FULL() && !IN_RESET() && esp_cpu_get_cycle_count() - t0 < limit)
                ;
            if (IN_RESET())
                result = FEED_RESET;
            else if (FULL())
                result = fed <= 1 ? FEED_NO_LOADER : FEED_STOPPED;
            else if (!offer())
                result = IN_RESET() ? FEED_RESET : FEED_STOPPED;
            if (result != FEED_DONE)
                break;
            fed++;
        }
        taskEXIT_CRITICAL(&mux);
    }

    if (result == FEED_DONE) {
        // The last byte (JP entry's high byte) is taken once FULL falls: the Z80 is in RAM
        uint32_t t0 = esp_cpu_get_cycle_count();
        while (FULL() && esp_cpu_get_cycle_count() - t0 < FEED_TAKE_US * CYCLES_PER_US)
            ;
        if (FULL())
            result = FEED_STOPPED;
    }
    if (result != FEED_RESET)
        LO(PIN_LOAD);   // the Spectrum's ROM is back (in a reset, LOAD stays on for the next feed)
    return result;
}
