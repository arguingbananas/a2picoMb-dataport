/*
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef _MB_CORE_H
#define _MB_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#if defined(__arm__) || defined(__thumb__)
#include <hardware/sync.h>
#include <hardware/timer.h>
// Microsecond time for AY register writes: Core 1 stamps each write, Core 0 plays it at that time.
static __always_inline uint32_t mb_event_now(void) { return time_us_32(); }
#else
#define __dmb() __atomic_thread_fence(__ATOMIC_SEQ_CST)
extern uint32_t mb_host_time_us;   // host tests set the time themselves
static inline uint32_t mb_event_now(void) { return mb_host_time_us; }
#endif

#include "via6522.h"
#include "ayumi.h"
#include "ssi263.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MB_NUM_VIAS   2
#define MB_NUM_CHIPS  2
#define MB_NUM_QUEUES 2

// Writes wait in the queue until the renderer reaches their time (a few ms, more over Bluetooth),
// so the queue holds more than one render block's worth: 1024 is ~12 ms of a 6502 writing as fast
// as it can, and ~125 ms of 8 kHz sample playback. A queue past 3/4 full is drained at once (the
// writes lose their timing, not their effect), so a stalled renderer never drops writes.
#define AUDIO_QUEUE_CAPACITY 1024

// Audio event types
typedef enum {
    AY_EVENT_REGISTER_WRITE = 0,
    AY_EVENT_RESET          = 1
} ay_event_type_t;

// Audio event representation
typedef struct {
    uint8_t type;
    uint8_t reg;
    uint8_t value;
    uint32_t t_us;      // mb_event_now() when the 6502 wrote it
} ay_event_t;

// Single-Producer Single-Consumer lock-free ring buffer
typedef struct {
    ay_event_t buffer[AUDIO_QUEUE_CAPACITY];
    volatile uint32_t head;
    volatile uint32_t tail;
    volatile uint32_t overflow_count;
    volatile uint32_t high_water_mark;
} audio_queue_t;

// Diagnostic data structure for Mockingboard state & IRQ inspection
typedef struct {
    volatile uint32_t t1_clear_read_t1cl[2];
    volatile uint32_t t1_clear_write_t1ch[2];
    volatile uint32_t t1_clear_write_t1lh[2];
    volatile uint32_t t1_clear_write_ifr[2];
    volatile uint32_t irq_assert_count;
    volatile uint32_t irq_deassert_count;
    volatile uint8_t  last_ifr[2];
    volatile uint8_t  last_ier[2];
    volatile bool     irq_line_asserted;
} mb_diag_t;

extern mb_diag_t mb_diag;
extern via6522_t mb_vias[MB_NUM_VIAS];
extern audio_queue_t mb_audio_queues[MB_NUM_QUEUES];
extern ssi263_t mb_ssi263;
extern uint32_t mb_ssi263_ca1_seen; // Core 1 only: last ca1_word applied to VIA #1

// Core 1: apply pending SSI-263A CA1 transitions to VIA #1. Returns true if IFR changed.
bool mb_core_ssi263_sync_ca1(void);

// Time source for Core 0 timing (monotonic microseconds). Supplied by the platform
// layer so mb_core stays independent of SDK headers.
typedef uint64_t (*mb_time_us_fn_t)(void);
void mb_core_set_time_source(mb_time_us_fn_t fn);

// Core 1 bus and emulation engine

// Initialize Mockingboard core state (VIAs, AY registers, audio event queues)
void mb_core_init(void);

// Reset Mockingboard core state on Apple II bus reset
void mb_core_reset(void);

// Fast inline bus read (Apple II slot I/O read: $Cn00-$CnFF), in the current PHI0 cycle.
// Kept strictly inlined on the critical path to meet the 350ns timing budget.
static __always_inline uint8_t mb_core_bus_read(uint8_t offset) {
    int via_idx = (offset >> 7) & 1;
    uint8_t reg = offset & 0x0F;
    via6522_t *target_via = &mb_vias[via_idx];
    return via6522_read(target_via, reg);
}

// What the read changes, and its accounting (executed after a2pico_putdata to keep the critical
// path minimal)
static __always_inline void mb_core_bus_read_post(uint8_t offset) {
    int via_idx = (offset >> 7) & 1;
    uint8_t reg = offset & 0x0F;
    via6522_read_post(&mb_vias[via_idx], reg);
    if (reg == REG_T1CL) {
        mb_diag.t1_clear_read_t1cl[via_idx]++;
    }
}

// Bus write (Apple II slot I/O write: $Cn00-$CnFF) made in PHI0 cycle 'now' (mb_cycles() taken as
// the access arrived: the data comes at the end of the cycle, and Core 1 may get to it after that).
void mb_core_bus_write(uint8_t offset, uint8_t data, uint32_t now);

// SSI-263A bus access ($Cn40-$Cn7F, registers mirrored every 8 bytes).
// Read returns the cached value; write is non-blocking.
static __always_inline uint8_t ssi263_bus_read(uint8_t offset) {
    return ssi263_read(&mb_ssi263, offset & 0x07);
}

static __always_inline void ssi263_bus_write(uint8_t offset, uint8_t data) {
    ssi263_write(&mb_ssi263, offset & 0x07, data);
}

// Check if IRQ line should currently be asserted
static __always_inline bool mb_core_get_irq(void) {
    return via6522_get_irq(&mb_vias[0]) || via6522_get_irq(&mb_vias[1]);
}

// Update IRQ state and return true if IRQ line assertion changed
static __always_inline bool mb_core_update_irq(void) {
    bool assert_irq = mb_core_get_irq();

    mb_diag.last_ifr[0] = mb_vias[0].ifr;
    mb_diag.last_ier[0] = mb_vias[0].ier;
    mb_diag.last_ifr[1] = mb_vias[1].ifr;
    mb_diag.last_ier[1] = mb_vias[1].ier;

    if (assert_irq != mb_diag.irq_line_asserted) {
        if (assert_irq) {
            mb_diag.irq_assert_count++;
        } else {
            mb_diag.irq_deassert_count++;
        }
        mb_diag.irq_line_asserted = assert_irq;
        return true;
    }
    return false;
}

// Work for Core 1 between bus accesses that is not yet done (Core 1 only): an interrupt line
// update after a timer time-out or CA1 strobe.
extern bool mb_tick_pending_irq;

// A reset of the Mockingboard asked for by the Apple II's reset line (mb_core_request_reset()),
// carried out by Core 1 between steps (mb_core_step_reset()). Doing it there instead of in the
// reset interrupt means it can't land in the middle of a step that would then undo part of it (for
// example raise /IRQ again from flags the reset has just cleared).
extern volatile bool mb_reset_pending;

// From the reset interrupt (on Core 1): ask for the reset. The caller drives /IRQ low itself.
static __always_inline void mb_core_request_reset(void) {
    mb_reset_pending = true;
}

// The reset, if one is asked for: a piece of its own, which board.c runs only once nothing else is
// due. Its length doesn't matter because the a2pico library's reset interrupt stops the bus state
// machines while /RESET is held (and restarts them when it is released), so no access can arrive
// meanwhile; keep it where that holds. Sets *irq_level to 0. Returns true if it did the reset.
static __always_inline bool mb_core_step_reset(int *irq_level) {
    if (__builtin_expect(!mb_reset_pending, 1)) {
        return false;
    }
    mb_reset_pending = false;
    mb_core_reset();
    *irq_level = 0;
    return true;
}

// The work for Core 1 between bus accesses, in small pieces: board.c checks for a waiting bus access
// between them, so an access never waits for more than one piece. Nothing needs doing on the cycles
// in between: the timers are worked out from the cycle count (see via6522.h). Each returns true if
// it did something.

// The IRQ line, recomputed from the current IFR/IER and updated in the same piece (so a bus access
// can't clear a flag in between). When its state changes, sets *irq_level to the new level (0 or 1);
// the caller drives the pin. *irq_level is left alone otherwise. The mb_diag.last_ifr/last_ier
// snapshot is left to the next bus access's mb_core_update_irq(), to keep this short.
static __always_inline bool mb_core_step_irq(int *irq_level) {
    if (__builtin_expect(!mb_tick_pending_irq, 1)) {
        return false;
    }
    mb_tick_pending_irq = false;
    bool assert_irq = mb_core_get_irq();
    if (assert_irq != mb_diag.irq_line_asserted) {
        if (assert_irq) {
            mb_diag.irq_assert_count++;
        } else {
            mb_diag.irq_deassert_count++;
        }
        mb_diag.irq_line_asserted = assert_irq;
        *irq_level = assert_irq;
    }
    return true;
}

// Wi-Fi builds: before the work of a time-out that sets IFR bits 'flag' of VIA 'i', raise the IRQ line if
// they are enabled and it isn't up yet; then that was this step, and the next one does the time-out. The
// other builds do the time-out first and work the line out again after it (mb_core_step_irq), which takes
// longer than either step here: with the network's traffic slowing Core 1 a little, it could still be
// at it when the Apple II read the VIA in the time-out's own cycle, and the answer came too late. A
// read in between is right too: it allows for a time-out that is due (via6522_ifr_now()).
static __always_inline bool mb_core_timeout_irq(int i, uint32_t flag, int *irq_level) {
#if A2PICOMB_WIFI
    if (!mb_diag.irq_line_asserted && (mb_vias[i].ier & flag)) {
        mb_diag.irq_line_asserted = true;   // (irq_assert_count, which nothing reads, isn't kept here)
        *irq_level = 1;
        return true;
    }
#else
    (void)i;
    (void)flag;
    (void)irq_level;
#endif
    return false;
}

// A T1 time-out of VIA 'i' due by cycle 'now'.
static __always_inline bool mb_core_step_t1(int i, uint32_t now, int *irq_level) {
    if (__builtin_expect(!via6522_reached(now, mb_vias[i].t1_due), 1)) {
        return false;
    }
    if (mb_core_timeout_irq(i, mb_vias[i].t1_flag, irq_level)) {
        return true;
    }
#if A2PICOMB_WIFI
    via6522_t1_timeout(&mb_vias[i]);
#else
    mb_tick_pending_irq |= via6522_t1_timeout(&mb_vias[i]);
#endif
    return true;
}

// A T2 time-out of VIA 'i' due by cycle 'now'.
static __always_inline bool mb_core_step_t2(int i, uint32_t now, int *irq_level) {
    if (__builtin_expect(!via6522_t2_due(&mb_vias[i], now), 1)) {
        return false;
    }
    if (mb_core_timeout_irq(i, 0x20, irq_level)) {
        return true;
    }
    via6522_t2_timeout(&mb_vias[i]);
#if !A2PICOMB_WIFI
    mb_tick_pending_irq = true;
#endif
    return true;
}

// The SSI-263A phoneme strobe published by Core 0 (A/!R wired to VIA #1 CA1).
// IFR is only ever modified here on Core 1, so no read-modify-write race.
static __always_inline bool mb_core_step_ssi(void) {
    if (__builtin_expect(mb_ssi263.ca1_word == mb_ssi263_ca1_seen, 1)) {
        return false;
    }
    if (mb_core_ssi263_sync_ca1()) {
        mb_tick_pending_irq = true;
    }
    return true;
}

// One piece of the work due by cycle 'now', in this order: the IRQ line, T1 VIA 0, T1 VIA 1, T2
// VIA 0, T2 VIA 1, the SSI-263A strobe. Returns false when there was nothing to do.
static __always_inline bool mb_core_tick_step(uint32_t now, int *irq_level) {
    return mb_core_step_irq(irq_level) || mb_core_step_t1(0, now, irq_level) || mb_core_step_t1(1, now, irq_level) ||
           mb_core_step_t2(0, now, irq_level) || mb_core_step_t2(1, now, irq_level) || mb_core_step_ssi();
}

// All the steps due by cycle 'now'. Returns the new IRQ line level if it changed, or -1.
static __always_inline int mb_core_tick_all(uint32_t now) {
    int irq_level = -1;
    while (mb_core_tick_step(now, &irq_level)) {
    }
    return irq_level;
}

// Queue operations (internal inline helpers)
static inline void audio_queue_init(audio_queue_t *q) {
    q->head = 0;
    q->tail = 0;
    q->overflow_count = 0;
    q->high_water_mark = 0;
}

static __always_inline bool audio_queue_push(audio_queue_t *q, uint8_t reg, uint8_t value) {
    if ((q->head - q->tail) >= AUDIO_QUEUE_CAPACITY) {
        q->overflow_count++;
        return false;
    }
    q->buffer[q->head & (AUDIO_QUEUE_CAPACITY - 1)].type = AY_EVENT_REGISTER_WRITE;
    q->buffer[q->head & (AUDIO_QUEUE_CAPACITY - 1)].reg = reg;
    q->buffer[q->head & (AUDIO_QUEUE_CAPACITY - 1)].value = value;
    q->buffer[q->head & (AUDIO_QUEUE_CAPACITY - 1)].t_us = mb_event_now();
    __dmb();
    q->head++;
    MB_SEV();
    return true;
}

static __always_inline bool audio_queue_push_reset(audio_queue_t *q) {
    if ((q->head - q->tail) >= AUDIO_QUEUE_CAPACITY) {
        q->overflow_count++;
        return false;
    }
    q->buffer[q->head & (AUDIO_QUEUE_CAPACITY - 1)].type = AY_EVENT_RESET;
    q->buffer[q->head & (AUDIO_QUEUE_CAPACITY - 1)].reg = 0;
    q->buffer[q->head & (AUDIO_QUEUE_CAPACITY - 1)].value = 0;
    q->buffer[q->head & (AUDIO_QUEUE_CAPACITY - 1)].t_us = mb_event_now();
    __dmb();
    q->head++;
    MB_SEV();
    return true;
}

static inline bool audio_queue_peek(const audio_queue_t *q, ay_event_t *ev) {
    if (q->head == q->tail) {
        return false;
    }
    __dmb();
    *ev = q->buffer[q->tail & (AUDIO_QUEUE_CAPACITY - 1)];
    return true;
}

static inline bool audio_queue_pop(audio_queue_t *q, ay_event_t *ev) {
    if (q->head == q->tail) {
        return false;
    }
    *ev = q->buffer[q->tail & (AUDIO_QUEUE_CAPACITY - 1)];
    __dmb();
    q->tail++;
    return true;
}

// Internal AY synthesis (ay_audio.c)
void ay_audio_init(void);
void ay_audio_produce_pcm(int16_t *pcm_buffer, int num_samples);
void ay_audio_write_reg(uint8_t chip_index, uint8_t reg, uint8_t value);
void ay_audio_reset(uint8_t chip_index);
void ay_audio_handle_event(uint8_t chip_index, const ay_event_t *ev);
uint32_t ay_audio_get_pcm_calls(void);
int16_t ay_audio_get_last_max_amp(void);
uint8_t ay_audio_get_reg(uint8_t chip_index, uint8_t reg);
void ay_audio_get_and_reset_pcm_stats(uint32_t *pcm_samples, int16_t *min_val, int16_t *max_val,
                                      uint32_t *silent_samples, uint32_t *max_silent_run);
uint32_t ay_audio_get_last_pcm_us(void);
void ay_audio_trigger_timing_sample(void);

// Core 0 audio synthesis and task

// Initialize Core 0 audio synthesis subsystem
void mb_core_audio_init(void);

// Periodic task for Core 0: drains event queues and updates AYUMI state
void mb_core_task(void);

// Produce 16-bit stereo PCM audio samples (44.1 kHz). AY register writes are played at the time the
// 6502 made them: the block is placed on a timeline a little behind real time, and
// ay_audio_produce_pcm() calls mb_core_apply_due_events() to apply each write at its own sample.
void mb_core_produce_pcm(int16_t *pcm_buffer, int num_samples);

// For a backend that renders several blocks at once (Bluetooth: a whole packet of SBC frames when it
// is due): call this first with the total, then mb_core_produce_pcm() for each part. The timeline is
// then placed for the whole burst, so its last part still ends behind real time.
void mb_core_begin_render(int total_samples);

// For ay_audio_produce_pcm(): apply the AY writes due by this sample of the block being rendered;
// returns the sample at which the next one is due (num_samples if none is due in this block).
int mb_core_apply_due_events(int sample);

// Diagnostic getters
uint32_t mb_core_get_pcm_calls(void);
uint8_t mb_core_get_ay_reg(uint8_t chip_index, uint8_t reg);
void mb_core_trigger_timing_sample(void);
uint32_t mb_core_get_last_pcm_us(void);
void mb_core_get_and_reset_pcm_stats(uint32_t *pcm_samples, int16_t *min_val, int16_t *max_val,
                                     uint32_t *silent_samples, uint32_t *max_silent_run);
uint32_t mb_core_get_audio_event_count(uint8_t queue_idx);

// Core 0 mock injection helpers for standalone SSI-263A speech testing
void mb_core_ssi263_inject_reg(uint8_t reg, uint8_t data);
bool mb_core_ssi263_is_active(void);

#ifdef __cplusplus
}
#endif

#endif // _MB_CORE_H

