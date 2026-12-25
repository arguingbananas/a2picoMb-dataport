/*
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#include "phi0_counter.h"

#include <hardware/dma.h>
#include <hardware/pio.h>
#include <hardware/pio_instructions.h>

#include "a2pico2.pio.h"   // the a2pico library's pins: GPIO_PHI0

#include "via6522.h"       // MB_BUS_DATA

volatile uint32_t MB_BUS_DATA phi0_mirror;

// Four instructions: count each cycle (a rising then a falling edge of PHI0), pushing the count.
//   loop: wait 1 gpio PHI0 [31]
//         wait 0 gpio PHI0
//         in y, 32 [31]   ; autopush: the count goes to the RX FIFO at once, then the delay
//         jmp y-- loop    ; y counts down from 0, so the mirror holds minus the cycles
// The [31] delays ignore PHI0 for 32 clocks (~140 ns at 225 MHz) after each edge, so ringing can't
// count as an extra cycle (the a2pico library's "sync" program does the same); a PIO delay comes
// after its instruction, so the count is still pushed straight after the falling edge.
// Both branches of "jmp y--" lead to the first instruction, so it is a plain counter.
void phi0_counter_init(void) {
    uint16_t code[4] = {
        pio_encode_wait_gpio(true, GPIO_PHI0) | pio_encode_delay(31),
        pio_encode_wait_gpio(false, GPIO_PHI0),
        pio_encode_in(pio_y, 32) | pio_encode_delay(31),
        pio_encode_jmp_y_dec(0),
    };
    const pio_program_t program = {
        .instructions = code, .length = 4, .origin = -1,
        .pio_version = 0, .used_gpio_ranges = 1,   // GPIO 0-15: pio2's GPIO base must stay 0
    };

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
