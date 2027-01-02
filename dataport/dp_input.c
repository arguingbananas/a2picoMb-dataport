/*
 * Keys and joystick from the Apple II: see dp_input.h.
 * SPDX-License-Identifier: MIT
 */
#include "dp_input.h"

#include <hardware/sync.h>

volatile uint32_t dp_input_joy, dp_input_lost;
static volatile uint32_t key_wr, key_rd;    // counted on and on (Core 1, Core 0)
static volatile uint8_t __scratch_x("dp_input") key[DP_INPUT_KEYS];     // (see dp_cmd.c)
static uint32_t given[2], given_n;

void __noinline __scratch_x("dp_input_write") dp_input_write(uint32_t reg, uint32_t data) {
    data &= 0xFF;
    if (reg == 0x4) {
        uint32_t wr = key_wr;
        if (wr - key_rd < DP_INPUT_KEYS) {
            key[wr % DP_INPUT_KEYS] = (uint8_t)data;
            __dmb();
            key_wr = wr + 1;
        } else {
            dp_input_lost++;
        }
    } else if (reg == 0x7) {
        given_n += DP_INPUT_COUNT;
        dp_input_joy = given_n | DP_INPUT_JOYSTICK | (data & 7) << 16 | given[1] << 8 | given[0];
    } else {
        given[reg - 0x5] = data;
    }
}

uint32_t dp_input_peek(uint8_t *keys, uint32_t max) {
    uint32_t rd = key_rd, n = key_wr - rd;
    __dmb();
    if (n > max) {
        n = max;
    }
    for (uint32_t i = 0; i < n; i++) {
        keys[i] = key[(rd + i) % DP_INPUT_KEYS];
    }
    return n;
}

void dp_input_drop(uint32_t n) {
    __dmb();
    key_rd += n;
}

void dp_input_flush(void) {
    key_rd = key_wr;
}
