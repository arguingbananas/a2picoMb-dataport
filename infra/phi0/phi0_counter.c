/*
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#include "phi0_counter.h"

#include <hardware/dma.h>
#include <hardware/pio.h>
#include <hardware/pio_instructions.h>

// The a2pico library's PHI0 pin (GP1 on the A2Pico2): a Schmitt-trigger input without pulls.
#define PHI0_GPIO 1

volatile uint32_t phi0_mirror;

// Four instructions: count each cycle (a rising then a falling edge of PHI0), pushing the count.
//   loop: wait 1 gpio PHI0
//         wait 0 gpio PHI0
//         in y, 32        ; autopush: the count goes to the RX FIFO
//         jmp y-- loop    ; y counts down from 0, so the mirror holds minus the cycles
// Both branches of "jmp y--" lead to the first instruction, so it is a plain counter.
void phi0_counter_init(void) {
    uint16_t code[4] = {
        pio_encode_wait_gpio(true, PHI0_GPIO),
        pio_encode_wait_gpio(false, PHI0_GPIO),
        pio_encode_in(pio_y, 32),
        pio_encode_jmp_y_dec(0),
    };
    const pio_program_t program = {.instructions = code, .length = 4, .origin = -1};

    // pio2 is free on the RP2350 (the a2pico library uses pio0 and pio1)
    PIO pio = pio2;
    int sm = pio_claim_unused_sm(pio, true);
    uint offset = pio_add_program(pio, &program);

    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset, offset + 3);
    sm_config_set_in_shift(&c, false, true, 32);      // shift left, autopush at 32 bits
    pio_sm_init(pio, (uint)sm, offset, &c);
    pio_sm_exec(pio, (uint)sm, pio_encode_set(pio_y, 0));

    // Copy every pushed count into phi0_mirror, for ever (one transfer per PHI0 cycle, ~1 MHz)
    int ch = dma_claim_unused_channel(true);
    dma_channel_config dc = dma_channel_get_default_config((uint)ch);
    channel_config_set_transfer_data_size(&dc, DMA_SIZE_32);
    channel_config_set_read_increment(&dc, false);
    channel_config_set_write_increment(&dc, false);
    channel_config_set_dreq(&dc, pio_get_dreq(pio, (uint)sm, false));
    dma_channel_configure((uint)ch, &dc, (void *)&phi0_mirror, &pio->rxf[sm],
                          dma_encode_endless_transfer_count(), true);

    pio_sm_set_enabled(pio, (uint)sm, true);
}
