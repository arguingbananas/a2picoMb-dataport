/*
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#include "mb_core.h"
#include <string.h>

// Diagnostic state for Mockingboard state & IRQ inspection
mb_diag_t mb_diag = {0};

// 2 VIA instances (Single Mockingboard):
// mb_vias[0]: VIA #0 ($Cn00-$Cn0F)
// mb_vias[1]: VIA #1 ($Cn80-$Cn8F)
via6522_t mb_vias[MB_NUM_VIAS];

_Static_assert(sizeof(via6522_t) == 24, "via6522_t size must be 24 bytes");
_Static_assert(offsetof(via6522_t, t1_counter) == 14, "t1_counter offset must be 14");
_Static_assert(offsetof(via6522_t, timer_running) == 17, "timer_running offset must be 17");
_Static_assert(offsetof(via6522_t, t2_counter) == 20, "t2_counter offset must be 20");
_Static_assert(offsetof(via6522_t, t2_armed) == 23, "t2_armed offset must be 23");

// Audio Event Queues (Core 1 -> Core 0): VIA #0 (Left) and VIA #1 (Right)
audio_queue_t mb_audio_queues[MB_NUM_QUEUES];

// SSI-263A speech chip bus interface state ($Cn40-$Cn7F)
ssi263_t mb_ssi263;
uint32_t mb_ssi263_ca1_seen;
uint32_t mb_tick_pending_uf;
bool mb_tick_pending_irq;
static mb_time_us_fn_t mb_time_us;

void mb_core_set_time_source(mb_time_us_fn_t fn) {
    mb_time_us = fn;
}

bool MB_TIME_CRITICAL(mb_core_ssi263_sync_ca1)(void) {
    uint32_t word = __atomic_load_n(&mb_ssi263.ca1_word, __ATOMIC_ACQUIRE);
    uint32_t missed = (word >> 1) - (mb_ssi263_ca1_seen >> 1);
    bool level = (mb_ssi263_ca1_seen & 1) != 0;
    bool ifr_set = false;

    // Transitions strictly alternate, so replay them from the last seen level.
    for (uint32_t i = 0; i < missed; i++) {
        level = !level;
        ifr_set |= via6522_ca1_edge(&mb_vias[1], level);
    }
    mb_ssi263_ca1_seen = word;
    return ifr_set;
}

static uint32_t audio_event_count[MB_NUM_QUEUES] = {0};

// AY register address latch state for each VIA (R0-R15)
static uint8_t ay_selected_reg[MB_NUM_VIAS];

// AY-3-8913 register bit masks (R0-R15), kept in SRAM on ARM to avoid XIP stalls on Core 1
#if defined(__arm__) || defined(__thumb__)
static const uint8_t __attribute__((section(".time_critical.ay_reg_mask"))) ay_reg_mask[16] = {
#else
static const uint8_t ay_reg_mask[16] = {
#endif
    0xFF, // R0: Channel A Tone Period Fine (8-bit)
    0x0F, // R1: Channel A Tone Period Coarse (4-bit)
    0xFF, // R2: Channel B Tone Period Fine (8-bit)
    0x0F, // R3: Channel B Tone Period Coarse (4-bit)
    0xFF, // R4: Channel C Tone Period Fine (8-bit)
    0x0F, // R5: Channel C Tone Period Coarse (4-bit)
    0x1F, // R6: Noise Period (5-bit)
    0xFF, // R7: Enable / Mixer (8-bit)
    0x1F, // R8: Channel A Amplitude / Mode (5-bit)
    0x1F, // R9: Channel B Amplitude / Mode (5-bit)
    0x1F, // R10: Channel C Amplitude / Mode (5-bit)
    0xFF, // R11: Envelope Period Fine (8-bit)
    0xFF, // R12: Envelope Period Coarse (8-bit)
    0x0F, // R13: Envelope Shape / Cycle (4-bit)
    0x00, // R14: I/O Port A (not connected on AY-3-8913)
    0x00  // R15: I/O Port B (not connected on AY-3-8913)
};

// AY register shadow state for each VIA (2 VIAs x 16 registers)
static uint8_t ay_regs[MB_NUM_VIAS][16];

static __always_inline void handle_ay_orb_write(via6522_t *target_via, uint8_t data) {
    uint8_t ctrl = data & 0x07;
    int via_idx = target_via - mb_vias;

    if (ctrl == 0x07) { // LATCH
        ay_selected_reg[via_idx] = target_via->ora & 0x0F;
    } else if (ctrl == 0x06) { // WRITE
        uint8_t reg = ay_selected_reg[via_idx];
        ay_regs[via_idx][reg] = target_via->ora & ay_reg_mask[reg];
        audio_queue_push(&mb_audio_queues[via_idx], reg, target_via->ora);
    } else if (ctrl == 0x05) { // READ
        uint8_t reg = ay_selected_reg[via_idx];
        target_via->in_a = ay_regs[via_idx][reg];
    } else if (ctrl == 0x04) { // INACTIVE
        target_via->in_a = 0xFF;
    } else if (ctrl == 0x00) { // RESET
        for (int r = 0; r < 16; r++) {
            ay_regs[via_idx][r] = 0;
        }
        target_via->in_a = 0xFF;
        audio_queue_push_reset(&mb_audio_queues[via_idx]);
    }
}

void mb_core_init(void) {
    mb_tick_pending_uf = 0;
    mb_tick_pending_irq = false;
    for (int i = 0; i < MB_NUM_VIAS; i++) {
        via6522_init(&mb_vias[i]);
        ay_selected_reg[i] = 0;
        for (int r = 0; r < 16; r++) {
            ay_regs[i][r] = 0;
        }
    }
    for (int i = 0; i < MB_NUM_QUEUES; i++) {
        audio_queue_init(&mb_audio_queues[i]);
    }
    ssi263_init(&mb_ssi263);
    mb_ssi263_ca1_seen = mb_ssi263.ca1_word;
}

void MB_TIME_CRITICAL(mb_core_reset)(void) {
    mb_tick_pending_uf = 0;
    mb_tick_pending_irq = false;
    mb_diag.irq_line_asserted = false;
    for (int i = 0; i < MB_NUM_VIAS; i++) {
        via6522_reset(&mb_vias[i]);
        ay_selected_reg[i] = 0;
        for (int r = 0; r < 16; r++) {
            ay_regs[i][r] = 0;
        }
        audio_queue_push_reset(&mb_audio_queues[i]);
    }
    ssi263_reset(&mb_ssi263);
}

void MB_TIME_CRITICAL(mb_core_bus_write)(uint8_t offset, uint8_t data) {
    int via_idx = (offset >> 7) & 1;
    via6522_t *target_via = &mb_vias[via_idx];
    uint8_t reg = offset & 0x0F;

    if (reg == REG_T1CH && (target_via->ifr & 0x40)) {
        mb_diag.t1_clear_write_t1ch[via_idx]++;
    } else if (reg == REG_T1LH && (target_via->ifr & 0x40)) {
        mb_diag.t1_clear_write_t1lh[via_idx]++;
    } else if (reg == REG_IFR && (data & 0x40) && (target_via->ifr & 0x40)) {
        mb_diag.t1_clear_write_ifr[via_idx]++;
    }

    via6522_write(target_via, reg, data);

    if (reg == REG_ORB) {
        handle_ay_orb_write(target_via, data);
    }
}

void MB_TIME_CRITICAL(mb_core_handle_t1_underflow)(int via_idx, bool *irq_updated) {
    via6522_t *via = &mb_vias[via_idx];
    mb_diag.t1_underflow_count[via_idx]++;

    if (via->acr & 0x40) {
        via->ifr |= 0x40;
        *irq_updated = true;
    } else {
        if (!via->t1_underflowed) {
            via->ifr |= 0x40;
            via->t1_underflowed = true;
            *irq_updated = true;
        }
    }
    via->t1_counter = via->t1_latch;
}

void MB_TIME_CRITICAL(mb_core_handle_t2_underflow)(int via_idx, bool *irq_updated) {
    via6522_t *via = &mb_vias[via_idx];
    if (via->t2_armed) {
        via->ifr |= 0x20;
        via->t2_armed = 0;
        *irq_updated = true;
    }
}

// Core 0 audio and task

void mb_core_audio_init(void) {
    ay_audio_init();
}

// Timed AY writes. Core 1 stamps each register write with mb_event_now(); the renderer places each
// block it produces on a timeline that runs a little behind real time (the block's own length plus
// MB_RENDER_MARGIN_US, so every write it covers is already in the queue) and applies each write at
// the sample it falls on. Without this, all the writes since the last block land at once, at the
// block's start: fine for music (a few writes per 50 Hz frame), but sample playback through the
// volume registers (thousands of writes a second) is cut down to one level per ~1.45 ms block.
// The timeline advances by exactly the samples rendered, and is pulled gently toward its target so
// the two clocks (audio out, Pico timer) can't drift apart; it jumps only after a stall.
// Times are in 1/256 us, wrapping at 2^32 (16.7 s); only differences of a few seconds are compared.
// Producer and mb_core_task() both run on Core 0 in thread mode (USB: the DSP loop; Bluetooth: the
// polled BTstack run loop), so the queues still have a single consumer.
#define MB_SAMPLE_Q8        5805u       // 1e6 / 44100 us, in 1/256 us
#define MB_RENDER_MARGIN_US 2000u
#define MB_RENDER_SNAP_US   30000
#define MB_RENDER_IDLE_US   100000u     // no block for this long: apply writes as they come
#define MB_RENDER_SLEW_SHIFT 5          // each block corrects 1/32 of the timeline's error
// A queue fuller than this is drained at once by mb_core_task() even while blocks are rendered, down
// to MB_QUEUE_DRAIN_TO, so a stalled renderer (Bluetooth RF stall, a USB host that stops pulling
// audio) or a very fast writer loses timing, never writes.
#define MB_QUEUE_DRAIN_ABOVE (AUDIO_QUEUE_CAPACITY * 3 / 4)
#define MB_QUEUE_DRAIN_TO    (AUDIO_QUEUE_CAPACITY / 2)

static bool     render_valid;
static uint32_t render_q8;              // time of the next block's first sample
static uint32_t render_last_us;         // when the last block was produced
static uint32_t block_q8;               // time of sample 0 of the block being rendered
static int      block_len;

static __always_inline int32_t q8_until(uint32_t t_us, uint32_t at_q8) {
    return (int32_t)((t_us << 8) - at_q8);
}

int mb_core_apply_due_events(int sample) {
    uint32_t at = block_q8 + (uint32_t)sample * MB_SAMPLE_Q8;
    int next = block_len;
    for (int q = 0; q < MB_NUM_QUEUES; q++) {
        audio_queue_t *queue = &mb_audio_queues[q];
        ay_event_t ev;
        while (audio_queue_peek(queue, &ev)) {
            int32_t d = q8_until(ev.t_us, at);
            if (d > 0) {
                int k = sample + (int)(((uint32_t)d + MB_SAMPLE_Q8 - 1u) / MB_SAMPLE_Q8);
                if (k < next) {
                    next = k;
                }
                break;
            }
            audio_queue_pop(queue, &ev);
            audio_event_count[q]++;
            ay_audio_handle_event(q, &ev);
        }
    }
    return next;
}

void mb_core_task(void) {
    if (mb_time_us) {
        uint64_t now_us = mb_time_us();
        ssi263_process_events(&mb_ssi263, now_us);
        ssi263_tick(&mb_ssi263, now_us);
    }

    // While blocks are being produced, they apply the writes, each at its time. Once they stop, the
    // timeline is dropped (so the 32-bit idle test can't wrap round to "rendering" again).
    if (render_valid && (mb_event_now() - render_last_us) >= MB_RENDER_IDLE_US) {
        render_valid = false;
    }
    bool rendering = render_valid;

    for (int q = 0; q < MB_NUM_QUEUES; q++) {
        audio_queue_t *queue = &mb_audio_queues[q];
        uint32_t used = queue->head - queue->tail;
        if (used > queue->high_water_mark) {
            queue->high_water_mark = used;
        }

        ay_event_t ev;
        uint32_t keep = !rendering ? 0u : (used > MB_QUEUE_DRAIN_ABOVE ? MB_QUEUE_DRAIN_TO : used);
        while (used > keep && audio_queue_pop(queue, &ev)) {
            audio_event_count[q]++;
            ay_audio_handle_event(q, &ev);
            used--;
        }
    }
}

// Places the timeline for the next `total_samples` of audio, rendered now: their last sample ends
// MB_RENDER_MARGIN_US behind real time, so every write they cover is already queued.
static void place_timeline(int total_samples) {
    uint32_t now = mb_event_now();
    uint32_t span = (uint32_t)total_samples * MB_SAMPLE_Q8;
    uint32_t target = (now << 8) - span - (MB_RENDER_MARGIN_US << 8);
    int32_t err = (int32_t)(target - render_q8);
    // Snap after a stall (the timeline far behind), or as soon as these samples would end after now
    // (blocks rendered back to back: a USB prefill, a late Bluetooth timer catching up), since writes
    // the 6502 hasn't made yet would then land together at the start of the next block. Stepping
    // back is harmless: writes already applied stay applied.
    if (!render_valid || (now - render_last_us) >= MB_RENDER_IDLE_US ||
        err > (MB_RENDER_SNAP_US << 8) || err < -(int32_t)(MB_RENDER_MARGIN_US << 8)) {
        render_q8 = target;
        render_valid = true;
    } else {
        render_q8 += (uint32_t)(err >> MB_RENDER_SLEW_SHIFT);
    }
    render_last_us = now;
}

static int burst_left;                  // samples of a mb_core_begin_render() burst still to come

void mb_core_begin_render(int total_samples) {
    place_timeline(total_samples);
    burst_left = total_samples;
}

void mb_core_produce_pcm(int16_t *pcm_buffer, int num_samples) {
    if (burst_left > 0) {
        burst_left -= num_samples;      // part of a burst: the timeline was placed for all of it
    } else {
        place_timeline(num_samples);
    }
    block_q8 = render_q8;
    block_len = num_samples;
    ay_audio_produce_pcm(pcm_buffer, num_samples);   // calls mb_core_apply_due_events()
    render_q8 += (uint32_t)num_samples * MB_SAMPLE_Q8;
}

uint32_t mb_core_get_pcm_calls(void) {
    return ay_audio_get_pcm_calls();
}

uint8_t mb_core_get_ay_reg(uint8_t chip_index, uint8_t reg) {
    return ay_audio_get_reg(chip_index, reg);
}

void mb_core_trigger_timing_sample(void) {
    ay_audio_trigger_timing_sample();
}

uint32_t mb_core_get_last_pcm_us(void) {
    return ay_audio_get_last_pcm_us();
}

void mb_core_get_and_reset_pcm_stats(uint32_t *pcm_samples, int16_t *min_val, int16_t *max_val,
                                     uint32_t *silent_samples, uint32_t *max_silent_run) {
    ay_audio_get_and_reset_pcm_stats(pcm_samples, min_val, max_val, silent_samples, max_silent_run);
}

uint32_t mb_core_get_audio_event_count(uint8_t queue_idx) {
    if (queue_idx >= MB_NUM_QUEUES) return 0;
    return audio_event_count[queue_idx];
}

void mb_core_ssi263_inject_reg(uint8_t reg, uint8_t data) {
    uint64_t now_us = mb_time_us ? mb_time_us() : 0;
    ssi263_inject_reg(&mb_ssi263, reg, data, now_us);
}

bool mb_core_ssi263_is_active(void) {
    return mb_ssi263.phoneme_active;
}
