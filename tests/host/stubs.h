/*
 * What the stand-in renderer in stubs.c records, for the AY write timing tests.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef STUBS_H
#define STUBS_H
#include <stdint.h>

typedef struct {
    long sample;        /* rendered sample it was applied at; -1 if applied outside the renderer */
    uint8_t chip, reg, value;
    uint32_t t_us;      /* when the 6502 wrote it */
} stub_applied_t;

#define STUB_APPLIED_MAX 8192
extern stub_applied_t stub_applied[STUB_APPLIED_MAX];
extern int stub_applied_n;
extern long stub_samples;
extern uint32_t mb_host_time_us;
#endif
