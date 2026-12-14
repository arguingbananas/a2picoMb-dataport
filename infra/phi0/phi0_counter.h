/*
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef _PHI0_COUNTER_H
#define _PHI0_COUNTER_H

#include <stdint.h>

// A free-running count of the Apple II's PHI0 clock cycles, kept by hardware: a PIO state machine
// counts each cycle and a DMA channel copies the count to RAM, so reading it costs the CPU one load
// and nothing counts it. The idea (a PIO counter mirrored into RAM by DMA) is from
// kue-m/mockingboard-pico (MIT); this is a new implementation for the A2Pico2.
//
// The count wraps at 2^32 cycles (about 70 minutes); compare differences, not absolute values.
// It runs from phi0_counter_init(), including while the Apple II is held in reset or powered off
// (then it simply doesn't advance).
void phi0_counter_init(void);

// The cycles counted so far. The mirror lags the real count by about 10 system clocks (< 0.1 cycle).
extern volatile uint32_t phi0_mirror;
static inline uint32_t phi0_ticks(void) {
    return 0u - phi0_mirror;      // the state machine counts down
}

#endif
