/*
 * Host stand-in for the a2pico library, for test_dataport.c: the bus data the card would drive is
 * recorded in dp_test_bus instead.
 * SPDX-License-Identifier: MIT
 */
#ifndef A2PICO_HOST_STUB_H
#define A2PICO_HOST_STUB_H
#include <stdint.h>
#ifndef __always_inline
#define __always_inline inline __attribute__((always_inline))
#endif
extern uint32_t dp_test_bus;
static inline void a2pico_putdata(uint32_t data) { dp_test_bus = data & 0xFF; }
static inline uint32_t a2pico_getdata(void) { return dp_test_bus; }
#endif
