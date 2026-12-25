/*
 * Copyright (c) 2026 a2picoMb-dataport
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef _CRASH_H
#define _CRASH_H

#include <stdbool.h>

// Crash report (build option A2PICOMB_CRASH_REPORT): when the firmware crashes, panics or Core 0's
// main loop stops, note where in registers that survive a restart, restart the card, and say so on
// the USB serial port whenever a computer opens it. Without it Core 0 just stops: no sound, no USB,
// and no trace of why. Leaving breadcrumbs in the watchdog's scratch registers is an idea from
// ThomasFok/MegaFlash (MIT); this is a new implementation.
//
//   [CRASH] main loop stopped, core 0, pc=1000a1b2 lr=1000a0f1 cfsr=00000000 up=12 min
//
// Look the addresses up in the ELF of the same build: arm-none-eabi-addr2line -fe FILE.elf 1000a1b2

void crash_init(void);              // Core 0, first thing: picks up the report of the last run
void crash_watch(void);             // Core 0, just before the main loop: starts watching it
void crash_task(void);              // Core 0, every time round the main loop
void crash_alive(void);             // Core 0, from inside work that can take seconds but isn't stuck
const char *crash_report(void);     // the last run's report, or NULL if it didn't crash

#if A2PICOMB_CRASH_TEST
void crash_test(int c);
#endif

#endif /* _CRASH_H */
