/*
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#include "dp_window.h"

#include <a2pico.h>
#include <hardware/dma.h>
#include <hardware/pio.h>
#include <hardware/pio_instructions.h>

#include "dp_window.pio.h"

#define DPW_PIO pio2                        // free on the RP2350 apart from the PHI0 counter

static uint dpw_sm, dpw_offset;
// Core 0 sets these after a2pico_init() has started Core 1 (dpw_check_board), so Core 1 must load
// them each time: volatile.
static volatile bool dpw_on;
static uint32_t dpw_sink;                   // where dpw_set writes once the state machine is off
volatile uint32_t *volatile dpw_txf;
volatile uint32_t dpw_base;
volatile uint32_t dpw_core1_mask = 0x800;   // until dpw_init: Core 1 serves the whole window

void dpw_init(void) {
    PIO pio = DPW_PIO;
    dpw_sm = (uint)pio_claim_unused_sm(pio, true);
    dpw_offset = pio_add_program(pio, &dp_window_program);

    pio_sm_config c = dp_window_program_get_default_config(dpw_offset);
    sm_config_set_in_pins(&c, 2);                       // A0-A11 (GPIO 2-13)
    sm_config_set_in_pin_count(&c, 12);
    sm_config_set_jmp_pin(&c, 22);                      // R/W
    sm_config_set_in_shift(&c, true, true, 32);         // shift right (A0-A9 in first), autopush at 32
    sm_config_set_out_shift(&c, true, false, 32);       // A0 first out of the OSR
    sm_config_set_mov_status(&c, STATUS_TX_LESSTHAN, 1);
    pio_sm_init(pio, dpw_sm, dpw_offset, &c);
    pio_sm_exec(pio, dpw_sm, pio_encode_set(pio_x, 0)); // not this card's window
    dpw_txf = &pio->txf[dpw_sm];
    dpw_base = 0;

    // B copies one byte from the ring to the read state machine; A starts B with each address the
    // window state machine pushes (written to B's read address, which triggers it).
    uint ch_a = (uint)dma_claim_unused_channel(true);
    uint ch_b = (uint)dma_claim_unused_channel(true);

    dma_channel_config b = dma_channel_get_default_config(ch_b);
    channel_config_set_transfer_data_size(&b, DMA_SIZE_8);
    channel_config_set_read_increment(&b, false);
    channel_config_set_write_increment(&b, false);
    channel_config_set_high_priority(&b, true);
    dma_channel_configure(ch_b, &b, &A2_PIO->txf[SM_READ], NULL, 1, false);

    dma_channel_config a = dma_channel_get_default_config(ch_a);
    channel_config_set_transfer_data_size(&a, DMA_SIZE_32);
    channel_config_set_read_increment(&a, false);
    channel_config_set_write_increment(&a, false);
    channel_config_set_dreq(&a, pio_get_dreq(pio, dpw_sm, false));
    channel_config_set_high_priority(&a, true);
    dma_channel_configure(ch_a, &a, &dma_hw->ch[ch_b].al3_read_addr_trig, &pio->rxf[dpw_sm],
                          dma_encode_endless_transfer_count(), true);

    dpw_on = true;
    dpw_core1_mask = 0x400;                             // Core 1 keeps $CC00-$CFFE only
    pio_sm_set_enabled(pio, dpw_sm, true);
}

void dpw_check_board(void) {
    if (a2pico_sd() || a2pico_radio()) {                // boards with ENBL on GPIO 26
        return;
    }
    // An A2Pico2 Lite without the radio: GPIO 26 is /DEVSEL, and IOSTRB has a pin of its own, so the
    // state machine would never see a window read. Stop it and let Core 1 serve the whole window.
    dpw_on = false;
    pio_sm_set_enabled(DPW_PIO, dpw_sm, false);
    dpw_txf = &dpw_sink;                                // a stopped FIFO would fill and drop bases
    dpw_core1_mask = 0x800;
}

// /RESET falling: stop answering at once. Rising: start again with the window not this card's
// (Core 1 drops its claim on reset too), and nothing left in either FIFO.
void __time_critical_func(dpw_reset)(bool asserted) {
    PIO pio = DPW_PIO;
    if (!dpw_on) {
        return;
    }
    if (asserted) {
        pio_sm_set_enabled(pio, dpw_sm, false);
        dpw_base = 0;
    } else {
        pio_sm_clear_fifos(pio, dpw_sm);
        pio_sm_restart(pio, dpw_sm);
        pio_sm_exec(pio, dpw_sm, pio_encode_set(pio_x, 0));
        pio_sm_exec(pio, dpw_sm, pio_encode_jmp(dpw_offset + dp_window_wrap_target));
        dpw_base = 0;
        pio_sm_set_enabled(pio, dpw_sm, true);
    }
}

#if A2PICOMB_PHI0_TESTREGS
void __time_critical_func(dpw_test_delay)(uint32_t delay) {
    // after both address samples (is_read + 0 and + 1), before the push
    static const uint8_t at[4] = {
        dp_window_offset_is_read + 1, dp_window_offset_is_read + 2, dp_window_offset_is_read + 3,
        dp_window_offset_is_read + 5,
    };
    if (!dpw_on) {
        return;
    }
    PIO pio = DPW_PIO;
    pio_sm_set_enabled(pio, dpw_sm, false);
    for (uint i = 0; i < 4; i++) {
        uint32_t d = delay > 31 ? 31 : delay;
        delay -= d;
        uint16_t op = dp_window_program.instructions[at[i]];
        pio->instr_mem[dpw_offset + at[i]] = (op & ~pio_encode_delay(31)) | pio_encode_delay(d);
    }
    pio_sm_restart(pio, dpw_sm);                        // keeps X, the window's base
    pio_sm_exec(pio, dpw_sm, pio_encode_jmp(dpw_offset + dp_window_wrap_target));
    pio_sm_set_enabled(pio, dpw_sm, true);
}
#endif
