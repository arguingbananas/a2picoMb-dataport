/*
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef DP_WINDOW_H
#define DP_WINDOW_H

#include <stdint.h>
#include <hardware/pio.h>

// The $C800 window served by DMA (dp_window.pio; docs/design/dma-read-table.md, phase 1).
// A state machine on pio2 and two DMA channels answer reads of $C800-$CBFF from the ring without
// Core 1; Core 1 only tells the state machine which block the window shows, or that it isn't this
// card's (dpw_set). Reads of $CC00-$CFFE (the same block again) stay with Core 1.

void dpw_init(void);                        // Core 0, before a2pico_init()
void dpw_check_board(void);                 // Core 0, after a2pico_init(): off on boards without ENBL
void dpw_reset(bool asserted);              // from the a2pico reset handler (Core 1, interrupt)

extern volatile uint32_t *volatile dpw_txf; // the state machine's TX FIFO (a dummy once it's off)
extern volatile uint32_t dpw_base;          // the base it was last sent (Core 1; the reset handler clears it)
extern volatile uint32_t dpw_core1_mask;    // window reads Core 1 serves: addr & mask != 0

// Core 1: base = the current block's address >> 10, or 0 when the window isn't this card's.
// Timing: the state machine takes the base at the next select, and Core 1 sends it after handling
// the access that changed it, well within 1 us (Core 1's slowest read, by read_latency.py's
// --limit, is 96 cycles, about 480 ns, so it can't fall further behind the bus than that). The 6502 can't read the window sooner than the
// next instruction after $C0n0, $C0n1, $C0n9 or a $Cn10-$Cn3F claim: an absolute read is that
// instruction's 4th cycle, about 3 us later, so the base is in time. (dpwindow_check.py reads
// the window in the instruction straight after each $C0n0 and after a claim.)
// Sends it only when it changes, so the 4-entry FIFO can't fill: the state machine empties it on
// every select, and Core 1 sends at most one base per access.
static __always_inline void dpw_set(uint32_t base) {
    if (base != dpw_base) {
        // The FIFO first, then dpw_base. The reset handler interrupts Core 1 and can land between
        // the two; a short /RESET glitch runs both edges there, which empties the FIFO and zeroes
        // X and dpw_base. Sent first, the old base is cleared with the FIFO, and dpw_base, set
        // after, stays non-zero, so the reset step's sync still sends the 0. (In the other order
        // the old base would reach the state machine after the reset, and dpw_base = 0 would keep
        // the sync from sending the 0: the card would answer $C800 over another card's ROM.)
        *dpw_txf = base;
        dpw_base = base;
    }
}

#if A2PICOMB_PHI0_TESTREGS
// Test builds: hold every window read back by about delay PIO clocks (5 ns each; 0-124), to measure
// how much time the DMA path leaves before the Apple II reads the bus.
void dpw_test_delay(uint32_t delay);
#endif

#endif
