/*
 * Keys and joystick from the Apple II to a computer (Wi-Fi builds), while that sends a live stream (dp_net.h).
 * A program on the Apple II writes:
 *   $C0n4  a key. Up to DP_INPUT_KEYS wait for the network; more are dropped and counted
 *   $C0n5  the joystick's first direction, 0-255
 *   $C0n6  the second
 *   $C0n7  the buttons, bits 0-2; passes on all three. Only the newest counts
 * Nothing else of what is typed on the Apple II goes out. Ctrl-Reset takes the joystick back.
 *
 * Core 1 adds keys and Core 0 takes them; the joystick is one word, so that it is always a whole one.
 * SPDX-License-Identifier: MIT
 */
#ifndef DP_INPUT_H
#define DP_INPUT_H

#include <stdbool.h>
#include <stdint.h>
#include <pico/stdlib.h>

#define DP_INPUT_KEYS 32                    // a power of 2
#define DP_INPUT_JOYSTICK (1u << 24)        // a program has given one; below it buttons, second, first direction;
#define DP_INPUT_COUNT (1u << 25)           // above it how often it did, so that Core 0 can tell an old one

extern volatile uint32_t dp_input_joy, dp_input_lost;

// ---- Core 1 ----

void dp_input_write(uint32_t reg, uint32_t data);   // $C0n4-$C0n7 (not inline: it isn't pressed for time)
static __always_inline void dp_input_reset(void) { dp_input_joy = 0; }      // for the /RESET handler

// ---- Core 0 ----

uint32_t dp_input_peek(uint8_t *keys, uint32_t max);    // the first keys waiting; returns how many
void dp_input_drop(uint32_t n);             // they have been passed on
void dp_input_flush(void);                  // drop all

#endif
