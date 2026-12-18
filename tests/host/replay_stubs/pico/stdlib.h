// Host stand-in for the Pico SDK, for ay_audio.c in the replay test. SPDX-License-Identifier: MIT
#ifndef PICO_STDLIB_REPLAY_STUB_H
#define PICO_STDLIB_REPLAY_STUB_H
#include <stdint.h>
typedef uint64_t absolute_time_t;
static inline absolute_time_t get_absolute_time(void) { return 0; }   // only its render timing statistic
static inline uint64_t to_us_since_boot(absolute_time_t t) { return t; }
#endif
