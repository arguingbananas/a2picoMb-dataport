/*
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef _VIA6522_H
#define _VIA6522_H

#include <stdint.h>
#include <stdbool.h>

// What Core 1 reads to answer the bus. In the Wi-Fi build it goes in the RP2350's scratch X, a memory
// bank of its own (Core 1's stack is there too): the network's DMA and Core 0's copying keep the main
// banks busy, and the slowest register read then came too late for the Apple II now and then.
#if A2PICOMB_WIFI && (defined(__arm__) || defined(__thumb__))
#define MB_BUS_DATA __attribute__((section(".scratch_x.mb_bus")))
#else
#define MB_BUS_DATA
#endif

#ifndef __always_inline
#if defined(__GNUC__) || defined(__clang__)
#define __always_inline inline __attribute__((always_inline))
#else
#define __always_inline inline
#endif
#endif

#ifndef MB_TIME_CRITICAL
#if defined(__arm__) || defined(__thumb__)
#define MB_TIME_CRITICAL(name) __attribute__((section(".time_critical." #name))) name
#else
#define MB_TIME_CRITICAL(name) name
#endif
#endif

// 6522 Register Offsets
#define REG_ORB    0x00
#define REG_ORA    0x01
#define REG_DDRB   0x02
#define REG_DDRA   0x03
#define REG_T1CL   0x04
#define REG_T1CH   0x05
#define REG_T1LL   0x06
#define REG_T1LH   0x07
#define REG_T2CL   0x08
#define REG_T2CH   0x09
#define REG_SR     0x0A
#define REG_ACR    0x0B
#define REG_PCR    0x0C
#define REG_IFR    0x0D
#define REG_IER    0x0E
#define REG_ORA_NH 0x0F

// The Apple II's PHI0 cycle count, the clock the 6522's timers count. On the card it is kept by
// hardware (infra/phi0/phi0_counter.h: a PIO state machine counts every cycle and DMA mirrors the
// count into RAM), so the timers below need no work per cycle: a timer read is worked out from the
// count, and Core 1 only acts at a time-out. Host tests set the count themselves.
#if PICO_ON_DEVICE   // set by the Pico SDK for firmware builds (not by host builds, even on ARM)
extern volatile uint32_t phi0_mirror;
static __always_inline uint32_t mb_cycles(void) { return 0u - phi0_mirror; }   // the PIO counts down
#else
extern uint32_t mb_host_cycles;
static inline uint32_t mb_cycles(void) { return mb_host_cycles; }
#endif

// True once cycle 'now' has reached cycle 'due' (the count wraps at 2^32; deadlines are always less
// than 2^31 cycles ahead).
static __always_inline bool via6522_reached(uint32_t now, uint32_t due) {
    return (int32_t)(now - due) >= 0;
}

// The timers, as the 6522 runs them: a write to T1C-H or T2C-H in cycle W loads the latch N; the
// counter reads N in cycle W+1, N-1 in W+2, ..., 0 in W+N+1 and $FFFF in W+N+2, the time-out, when
// the interrupt flag is set (the datasheet's "N + 1.5 cycles" after the write). T1 then reloads from
// the latch and reads N in the next cycle, so it times out every N + 2 cycles (in one-shot mode it
// keeps counting the same way but sets its flag only once). T2 counts on down from $FFFF and never
// times out again until the next T2C-H write.
typedef struct {
    // 6522 register state
    uint8_t ora;       // Output register A (REG_ORA, REG_ORA_NH)
    uint8_t orb;       // Output register B (REG_ORB)
    uint8_t ddra;      // Data direction register A (1=output, 0=input)
    uint8_t ddrb;      // Data direction register B (1=output, 0=input)
    uint8_t acr;       // Auxiliary control register
    uint8_t pcr;       // Peripheral control register
    uint8_t ifr;       // Interrupt flag register (bits 0-6)
    uint8_t ier;       // Interrupt enable register (bits 0-6)
    uint8_t sr;        // Shift register

    // Port input levels (pin inputs when DDR bit is 0; default 0xFF)
    uint8_t in_a;
    uint8_t in_b;

    bool     t1_underflowed; // one-shot mode: IFR6 already set since the last T1C-H write
    uint8_t  t1_flag;        // the flag T1's next time-out sets: 0x40 (IFR6) or 0 (via6522_t1_arm())
    uint8_t  t2_armed;       // the flag T2's time-out sets: 0x20 (IFR5) in one-shot mode until it
                             // has timed out, else 0
    uint16_t t1_latch;
    uint16_t t2_latch;
    uint16_t t1_run;         // the latch T1 is counting down now (taken at the write or the reload)
    uint32_t t1_due;         // the cycle of T1's next time-out (the counter reads $FFFF then)
    uint32_t t2_due;         // the cycle in which T2 reads $FFFF (the counter is t2_due - now - 1)
} __attribute__((aligned(32))) via6522_t;   // 32 bytes: the bus code indexes it with a shift

typedef via6522_t via_t;

void via6522_init(via6522_t *via, uint32_t now);
void via6522_reset(via6522_t *via, uint32_t now);
// A register write in cycle 'now' (the cycle the 6502 made it in: it starts the timers).
void via6522_write(via6522_t *via, uint8_t reg, uint8_t data, uint32_t now);

// Work out the flag T1's next time-out sets: IFR6 in free-run mode, and in one-shot mode until it
// has timed out once since the last T1C-H write. Called when one of those changes.
static __always_inline void via6522_t1_arm(via6522_t *via) {
    via->t1_flag = ((via->acr & 0x40) || !via->t1_underflowed) ? 0x40 : 0;
}

// T1's time-out, in cycle via->t1_due: sets its flag, reloads from the latch and sets the next
// time-out. Kept short and without branches: a bus access that arrives meanwhile waits for it.
// Returns true if it set the flag.
static __always_inline bool via6522_t1_timeout(via6522_t *via) {
    uint32_t flag = via->t1_flag;
    uint32_t free_run = via->acr & 0x40;
    via->ifr |= (uint8_t)flag;
    via->t1_flag = (uint8_t)(flag & free_run);     // one-shot mode: no flag until the next write
    via->t1_underflowed |= !free_run;
    via->t1_run = via->t1_latch;
    via->t1_due += (uint32_t)via->t1_latch + 2;
    return flag != 0;
}

// T2's time-out, in cycle via->t2_due, while armed: sets IFR5 once.
static __always_inline void via6522_t2_timeout(via6522_t *via) {
    via->ifr |= 0x20;
    via->t2_armed = 0;
}

static __always_inline bool via6522_t2_due(const via6522_t *via, uint32_t now) {
    return via->t2_armed && via6522_reached(now, via->t2_due);
}

static __always_inline bool via6522_due(const via6522_t *via, uint32_t now) {
    return via6522_reached(now, via->t1_due) || via6522_t2_due(via, now);
}

// Bring both timers up to cycle 'now': every time-out due by then, in order. Core 1 normally does
// this as each falls due (mb_core_tick_step()); after a read that clears a timer flag it is done for
// the read's own cycle first (via6522_read_post()). Returns true if an interrupt flag was set.
bool via6522_catch_up(via6522_t *via, uint32_t now);

// The counters in cycle 'now', worked out without changing anything (a read must answer quickly).
// Time-outs Core 1 hasn't handled yet (t1_due already reached) are allowed for: the counter reads
// $FFFF in each time-out cycle and N, N-1, ... after it, as it will once they are handled.
static __always_inline uint16_t via6522_t1_value(const via6522_t *via, uint32_t now) {
    int32_t d = (int32_t)(now - via->t1_due);
    if (__builtin_expect(d >= 0, 0)) {
        uint32_t j = (uint32_t)d, period = (uint32_t)via->t1_latch + 2;
        if (__builtin_expect(j >= period, 0)) {         // more than a period behind: only with a
            j -= period;                                // latch of a few cycles, or a stall
            if (__builtin_expect(j >= period, 0)) {
                j %= period;                            // two or more: a division (~10 cycles more)
            }
        }
        return j == 0 ? 0xFFFF : (uint16_t)(via->t1_latch + 1 - j);
    }
    // N+1 only in the time-out cycle itself (from the write's next cycle the count starts at N)
    uint32_t v = (uint32_t)(-d - 1);
    return (v == (uint32_t)via->t1_run + 1) ? 0xFFFF : (uint16_t)v;
}

static __always_inline uint16_t via6522_t2_value(const via6522_t *via, uint32_t now) {
    return (uint16_t)(via->t2_due - now - 1);
}

// The interrupt flags in cycle 'now', with those of time-outs due by then that Core 1 hasn't handled
// yet. Without branches, so it costs the same either way.
static __always_inline uint32_t via6522_ifr_now(const via6522_t *via, uint32_t now) {
    uint32_t t1_ahead = (uint32_t)((int32_t)(now - via->t1_due) >> 31);   // all ones before it
    uint32_t t2_ahead = (uint32_t)((int32_t)(now - via->t2_due) >> 31);
    return via->ifr | (via->t1_flag & ~t1_ahead) | (via->t2_armed & ~t2_ahead);
}

// CA1 input edge. Sets IFR bit 1 when the edge matches PCR bit 0 polarity
// (PCR bit 0 == 0: negative edge, == 1: positive edge). Returns true if IFR was set.
static inline bool via6522_ca1_edge(via6522_t *via, bool rising) {
    bool active = rising ? ((via->pcr & 0x01) != 0) : ((via->pcr & 0x01) == 0);
    if (active) {
        via->ifr |= 0x02;
    }
    return active;
}

// CA1 level update. *level holds the previous pin level (kept by the caller).
// Returns true if IFR bit 1 was set.
static inline bool via6522_set_ca1(via6522_t *via, bool *level, bool new_level) {
    if (*level == new_level) {
        return false;
    }
    *level = new_level;
    return via6522_ca1_edge(via, new_level);
}

static inline bool via6522_get_irq(const via6522_t *via) {
    return (via->ifr & via->ier & 0x7F) != 0;
}

// The cycle of the last T1C-L or T2C-L read, for via6522_read_post() (Core 1 only).
extern uint32_t via6522_read_now;

// A register read in the current cycle. It only works out the value: what a read changes (reading
// T1C-L or T2C-L clears a timer flag) is left to via6522_read_post(), after the data is on the bus.
static __always_inline uint8_t via6522_read(via6522_t *via, uint8_t reg) {
    switch (reg & 0x0F) {
    case REG_ORB: // $00
        via->ifr &= ~0x18; // clear bit 4 (CB1), bit 3 (CB2)
        return (via->orb & via->ddrb) | (via->in_b & ~via->ddrb);

    case REG_ORA: // $01
        via->ifr &= ~0x03; // clear bit 1 (CA1), bit 0 (CA2)
        return (via->ora & via->ddra) | (via->in_a & ~via->ddra);

    case REG_DDRB: // $02
        return via->ddrb;

    case REG_DDRA: // $03
        return via->ddra;

    case REG_T1CL: { // $04 (clears IFR6: via6522_read_post())
        uint32_t now = mb_cycles();
        via6522_read_now = now;
        return via6522_t1_value(via, now) & 0xFF;
    }

    case REG_T1CH: // $05
        return via6522_t1_value(via, mb_cycles()) >> 8;

    case REG_T1LL: // $06
        return via->t1_latch & 0xFF;

    case REG_T1LH: // $07
        return (via->t1_latch >> 8) & 0xFF;

    case REG_T2CL: { // $08 (clears IFR5: via6522_read_post())
        uint32_t now = mb_cycles();
        via6522_read_now = now;
        return via6522_t2_value(via, now) & 0xFF;
    }

    case REG_T2CH: // $09
        return via6522_t2_value(via, mb_cycles()) >> 8;

    case REG_SR: // $0A
        via->ifr &= ~0x04; // clear bit 2 (SR)
        return via->sr;

    case REG_ACR: // $0B
        return via->acr;

    case REG_PCR: // $0C
        return via->pcr;

    case REG_IFR: { // $0D
        uint32_t f = via6522_ifr_now(via, mb_cycles());
        return (((f & via->ier & 0x7F) != 0) ? 0x80 : 0x00) | (f & 0x7F);
    }

    case REG_IER: // $0E
        return via->ier | 0x80;

    case REG_ORA_NH: // $0F
        return (via->ora & via->ddra) | (via->in_a & ~via->ddra);

    default:
        return 0xFF;
    }
}

// What a read changes, done after the data is on the bus: reading T1C-L clears IFR6 and T2C-L
// clears IFR5, after any time-out due by the read's own cycle (so a time-out in that very cycle is
// cleared by it, not set again after it).
static __always_inline void via6522_read_post(via6522_t *via, uint8_t reg) {
    if (reg == REG_T1CL || reg == REG_T2CL) {
        if (__builtin_expect(via6522_due(via, via6522_read_now), 0)) {
            via6522_catch_up(via, via6522_read_now);
        }
        via->ifr &= (reg == REG_T1CL) ? ~0x40 : ~0x20;
    }
}

#endif // _VIA6522_H
