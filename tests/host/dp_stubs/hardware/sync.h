// Host stand-in for the Pico SDK, for test_dataport.c: one thread, so no barrier is needed.
// SPDX-License-Identifier: MIT
#ifndef HARDWARE_SYNC_HOST_STUB_H
#define HARDWARE_SYNC_HOST_STUB_H
#define __dmb() ((void)0)
#include <stdint.h>
static inline uint32_t save_and_disable_interrupts(void) { return 0; }
static inline void restore_interrupts(uint32_t status) { (void)status; }
#endif
