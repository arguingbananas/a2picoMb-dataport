/*
 * Writing the card's flash while Core 1 goes on serving the bus: see card_flash.h.
 *
 * SPDX-License-Identifier: MIT
 */
#include "card_flash.h"

#include <hardware/flash.h>
#include <hardware/gpio.h>
#include <hardware/structs/io_bank0.h>
#include <hardware/sync.h>
#include <pico/time.h>

#define GPIO_RESET 27              // the slot's /RESET (a2pico2.pio), which Core 1 has an interrupt on
#define RESET_FALL (GPIO_IRQ_EDGE_FALL << 4 * (GPIO_RESET % 8))
#define RESET_RISE (GPIO_IRQ_EDGE_RISE << 4 * (GPIO_RESET % 8))

static io_rw_32 *reset_irq(void) { return &io_bank0_hw->proc1_irq_ctrl.inte[GPIO_RESET / 8]; }

uint32_t card_flash_hold_reset(void) {
    uint32_t edges = *reset_irq();
    *reset_irq() = 0;
    busy_wait_us(1000);             // Core 1 may just have entered it: it takes far less than this
    return edges;
}

// The falling edge first, until Core 1 has dealt with it. Given both at once (a short reset), a2pico's
// handler only stops the bus, and doesn't start it again.
void card_flash_release_reset(uint32_t edges) {
    *reset_irq() = edges & ~RESET_RISE;
    for (uint32_t start = time_us_32(); (io_bank0_hw->intr[GPIO_RESET / 8] & RESET_FALL & edges) && time_us_32() - start < 1000; ) {
        tight_loop_contents();
    }
    *reset_irq() = edges;
}

void card_flash_write(uint32_t offset, const uint8_t *data, uint32_t len) {
    uint32_t irq = save_and_disable_interrupts(), edges = card_flash_hold_reset();
    flash_range_erase(offset, FLASH_SECTOR_SIZE);
    if (data) {
        flash_range_program(offset, data, len);
    }
    card_flash_release_reset(edges);
    restore_interrupts(irq);
}
