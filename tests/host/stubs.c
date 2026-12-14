/*
 * Host stubs for the Core 0 audio synthesis (ay_audio.c needs the Pico SDK). The unit tests
 * exercise the Core 1 bus model, and the timing of AY writes: the stand-in renderer below calls
 * mb_core_apply_due_events() as ay_audio_produce_pcm() does, and records where each write landed.
 *
 * SPDX-License-Identifier: MIT
 */
#include "mb_core.h"
#include "stubs.h"

void ay_audio_init(void) {}
uint32_t mb_host_time_us;
uint32_t mb_host_cycles;             /* the PHI0 cycle count (mb_cycles()) */

stub_applied_t stub_applied[STUB_APPLIED_MAX];
int stub_applied_n;
long stub_samples;                  /* samples rendered so far */
static long stub_at = -1;           /* sample being rendered (-1: outside the renderer) */

void ay_audio_produce_pcm(int16_t *pcm_buffer, int num_samples) {
    (void)pcm_buffer;
    int next_event = 0;
    for (int i = 0; i < num_samples; i++) {
        if (i == next_event) {
            stub_at = stub_samples + i;
            next_event = mb_core_apply_due_events(i);
        }
    }
    stub_samples += num_samples;
    stub_at = -1;
}
void ay_audio_handle_event(uint8_t chip_index, const ay_event_t *ev) {
    if (stub_applied_n < STUB_APPLIED_MAX) {
        stub_applied[stub_applied_n++] = (stub_applied_t){stub_at, chip_index, ev->reg, ev->value, ev->t_us};
    }
}
uint32_t ay_audio_get_pcm_calls(void) { return 0; }
uint8_t ay_audio_get_reg(uint8_t chip_index, uint8_t reg) { (void)chip_index; (void)reg; return 0; }
void ay_audio_get_and_reset_pcm_stats(uint32_t *pcm_samples, int16_t *min_val, int16_t *max_val,
                                      uint32_t *silent_samples, uint32_t *max_silent_run) {
    *pcm_samples = 0; *min_val = 0; *max_val = 0; *silent_samples = 0; *max_silent_run = 0;
}
uint32_t ay_audio_get_last_pcm_us(void) { return 0; }
void ay_audio_trigger_timing_sample(void) {}
