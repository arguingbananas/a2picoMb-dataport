/*
 * Copyright (c) 2026 a2picoMb-dataport
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>

#include <pico/stdlib.h>
#include <hardware/clocks.h>
#include <hardware/exception.h>
#include <hardware/sync.h>
#include <hardware/structs/scb.h>
#include <hardware/structs/systick.h>
#include <hardware/structs/watchdog.h>
#include <hardware/watchdog.h>

#include "crash.h"

// Watchdog scratch registers 0-3 (4-7 are the SDK's): they survive the restart, not power-off
#define S_KIND 0                    // MAGIC | minutes since the start (at most 255) << 8 | core << 4 | kind
#define S_PC   1
#define S_LR   2
#define S_CFSR 3                    // the fault status register
#define MAGIC  0xC4A50000u

enum { K_NONE, K_FAULT, K_PANIC, K_STOPPED, K_WATCHDOG };

#define STOPPED_MS  5000u           // without crash_alive(): what may take longer calls it as it goes
#define WATCHDOG_MS 8000u           // for when even SysTick doesn't run

static char report[120];
static volatile bool turned;        // the main loop has been round, or crash_alive() called
static bool watching;
static uint32_t ticks, ticks_max;

static __attribute__((noreturn)) __used void crash_note(uint32_t kind, uint32_t pc, uint32_t lr) {
    uint64_t minutes = time_us_64() / 60000000u;
    watchdog_hw->scratch[S_PC] = pc;
    watchdog_hw->scratch[S_LR] = lr;
    watchdog_hw->scratch[S_CFSR] = scb_hw->cfsr;
    watchdog_hw->scratch[S_KIND] = MAGIC | (uint32_t)(minutes < 255 ? minutes : 255) << 8 | get_core_num() << 4 | kind;
    watchdog_reboot(0, 0, 0);
    while (true) {
        tight_loop_contents();
    }
}

// frame: what the exception stacked (r0-r3, r12, lr, pc, xPSR). After a stack overflow, or a fault in
// the stacking itself, there is none: what lies there is old data, so say 0 (cfsr shows it).
#define NO_FRAME (1u << 20 | 1u << 12 | 1u << 4)        // CFSR: STKOF, STKERR, MSTKERR
static __attribute__((noreturn)) __used void crash_from(uint32_t kind, const uint32_t *frame) {
    bool ok = (uintptr_t)frame >= SRAM_BASE && (uintptr_t)frame < SRAM_END - 32 && !((uintptr_t)frame & 3) &&
              !(kind == K_FAULT && (scb_hw->cfsr & NO_FRAME));
    crash_note(kind, ok ? frame[6] : 0, ok ? frame[5] : 0);
}

#define FRAME_TO_R1 "tst lr, #4\n ite eq\n mrseq r1, msp\n mrsne r1, psp\n"

void __attribute__((naked)) isr_hardfault(void) {           // either core
    __asm volatile(FRAME_TO_R1 "movs r0, %0\n b crash_from\n" :: "i"(K_FAULT));
}

// The SDK's panic() jumps here (PICO_PANIC_FUNCTION_DOES_NOT_RETURN), so LR is still its caller's. It never
// returns there, and what follows is often another assert: 2 less is within the call itself.
void __attribute__((naked, noreturn)) crash_panic(__unused const char *fmt, ...) {
    __asm volatile("subs r1, lr, #2\n mov r2, r1\n movs r0, %0\n b crash_note\n" :: "i"(K_PANIC));
}

static __used void crash_tick(const uint32_t *frame) {
    if (turned) {
        turned = false;
        ticks = 0;
    } else if (++ticks > ticks_max) {
        crash_from(K_STOPPED, frame);
    }
}

static void __attribute__((naked)) isr_tick(void) {         // SysTick, above every interrupt
    __asm volatile(FRAME_TO_R1 "mov r0, r1\n b crash_tick\n");
}

void crash_init(void) {
    static const char *const kinds[] = { "?", "fault", "panic", "main loop stopped", "watchdog" };
    uint32_t w = watchdog_hw->scratch[S_KIND];
    uint32_t kind = w & 0xFu;
    // K_WATCHDOG is left there all the time the loop is watched, so it counts only if it was that
    // that restarted the card, not a firmware update or the reset button.
    if ((w & 0xFFFF0000u) == MAGIC && kind != K_NONE && kind <= K_WATCHDOG &&
        (kind != K_WATCHDOG || watchdog_enable_caused_reboot())) {
        if (kind == K_WATCHDOG) {
            snprintf(report, sizeof report, "[CRASH] watchdog: Core 0 stopped with its interrupts off\r\n");
        } else {
            snprintf(report, sizeof report, "[CRASH] %s, core %lu, pc=%08lx lr=%08lx cfsr=%08lx up=%lu min\r\n",
                     kinds[kind], (unsigned long)(w >> 4 & 1u), (unsigned long)watchdog_hw->scratch[S_PC],
                     (unsigned long)watchdog_hw->scratch[S_LR], (unsigned long)watchdog_hw->scratch[S_CFSR],
                     (unsigned long)(w >> 8 & 0xFFu));
        }
    }
    watchdog_hw->scratch[S_KIND] = 0;
}

void crash_watch(void) {
    uint32_t hz = clock_get_hz(clk_sys);
    uint32_t reload = hz / 20;                              // 50 ms: fits SysTick's 24 bits to 335 MHz
    ticks_max = STOPPED_MS / 50;
    turned = true;
    exception_set_exclusive_handler(SYSTICK_EXCEPTION, isr_tick);
    exception_set_priority(SYSTICK_EXCEPTION, PICO_HIGHEST_IRQ_PRIORITY);
    systick_hw->rvr = reload - 1;
    systick_hw->cvr = 0;
    systick_hw->csr = 7;                                    // processor clock, interrupt, on
    watchdog_hw->scratch[S_KIND] = MAGIC | K_WATCHDOG;
    watchdog_enable(WATCHDOG_MS, true);
    watching = true;
}

void crash_alive(void) {
    if (watching) {                 // (the watchdog isn't on before: watchdog_update() would restart the card)
        turned = true;
        watchdog_update();
    }
}

#if A2PICOMB_CRASH_TEST
// Crashes on demand, by a letter on the USB serial port: P panic, F fault, H main loop hangs,
// I it hangs with its interrupts off, J hangs in the USB interrupt
static volatile int test;

void crash_test(int c) {
    test = c;
    while (c == 'J') {
        tight_loop_contents();
    }
}

static void __noinline crash_test_now(void) {
    if (test == 'P') {
        panic("test");
    } else if (test == 'F') {
        *(volatile uint32_t *)0xF0000000u = 1;
    } else if (test == 'H' || test == 'I') {
        uint32_t save = test == 'I' ? save_and_disable_interrupts() : 0;
        while (true) {
            tight_loop_contents();
        }
        restore_interrupts(save);
    }
}
#endif

void crash_task(void) {
#if A2PICOMB_CRASH_TEST
    crash_test_now();
#endif
    crash_alive();
}

const char *crash_report(void) {
    return report[0] ? report : NULL;
}
