// The card's side of the mailbox (boards/spectrum/README.md): bytes from the Spectrum, replies to it,
// and the loader that feeds a program into the Spectrum's RAM at power-on and reset.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// Events in the card's queue: a byte from the Spectrum (0-255), a reset, or the end of a tune
#define EV_RESET    0x100
#define EV_TUNE_END 0x200 // | the tune's number (its low 8 bits)

extern volatile uint32_t mb_resets;    // Spectrum resets seen (each one also raises LOAD)
extern volatile uint32_t mb_ack_stuck; // times RXF stayed high after ACK

// Sets up the pins and the interrupts. Bytes and resets go into `events` (uint16_t each).
void mailbox_init(QueueHandle_t events);

// Takes a byte that is waiting but whose interrupt was missed. Call now and then.
void mailbox_poll(void);

// Sends a reply, one byte at a time, each once the Spectrum has read the one before. Gives up
// (false) after `timeout_ms` with no read, or if the Spectrum is reset.
bool mailbox_send(const uint8_t *data, size_t len, int timeout_ms);

// Loads `len` bytes into the Spectrum's RAM at `addr` and jumps to `entry`, by feeding the
// Z80 instructions through U4 (the loader, boards/spectrum/README.md). LOAD must be on (it is at
// power-on, and the reset interrupt turns it on); it is off afterwards, whatever the result.
typedef enum {
    FEED_DONE,      // the program is running
    FEED_NO_LOADER, // the Z80 didn't take the first byte: the BOOT jumper is off
    FEED_RESET,     // the Spectrum was reset part-way: feed again
    FEED_STOPPED,   // the Z80 stopped taking bytes part-way
} feed_result;
feed_result mailbox_feed(const uint8_t *prog, size_t len, uint16_t addr, uint16_t entry);

bool mailbox_in_reset(void); // /RESET is low now
