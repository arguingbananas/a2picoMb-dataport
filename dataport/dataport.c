/*
 * Data port, Core 0 side (from a2pico-dataport's main.c, MIT): check an uploaded clip when Core 1
 * says it's complete, and keep Core 1's RAM ring filled ahead by decoding it a frame at a time.
 * dp_task() does one small step per call so the audio rendering in the same loop keeps up: the
 * CRC is checked 4 KB at a time (a whole clip at once would hold Core 0 for ~35 ms, longer than
 * the USB audio buffer), and a frame is decoded only when the ring has room for it.
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>
#include <pico/stdlib.h>
#include <hardware/sync.h>

#include "dataport.h"
#include "clipdec.h"

#define DP_CRC_STEP 4096

// The host tests (tests/host) build this file with -DDP_TEST_HOOK=<function> to act at the moments
// Core 1 could interrupt Core 0's results; in the firmware the hooks are nothing.
#ifdef DP_TEST_HOOK
void DP_TEST_HOOK(int where);
#define HOOK(where) DP_TEST_HOOK(where)
#else
#define HOOK(where) ((void)0)
#endif

uint8_t dp_ring[DP_RING_BLOCKS][DP_BLOCK] __attribute__((aligned(DP_BLOCK)));   // DP_BLOCK: the DMA window
uint8_t dp_clipbuf[DP_CLIP_MAX] __attribute__((aligned(4)));
volatile uint32_t dp_ring_wr;     // blocks Core 0 has filled since the last restart (Core 0 writes)
volatile uint32_t dp_ring_ack;    // the restart request Core 0 has acted on (Core 0 writes)
volatile uint32_t dp_ring_req;    // restart requests (Core 1 writes)
volatile uint32_t dp_nframes;     // frames in the current clip; 0 = none (Core 0 writes)
volatile uint32_t dp_up_len;      // upload bytes received (Core 1 writes)
volatile uint32_t dp_up_state;    // DP_UP_* (both cores write, at different times)
volatile uint32_t dp_up_gen;      // uploads begun (Core 1 writes)
volatile uint32_t dp_commit_gen;  // dp_up_gen of the last committed upload (Core 1 writes)
volatile uint32_t dp_rd;          // the block being served since the last restart (Core 1 writes)
volatile bool dp_active;          // the $C800 window is this card's
volatile uint32_t dp_slen;        // stream length (Core 0 writes; Core 1 zeroes it when an upload begins)
uint32_t dp_spos;                 // stream position (Core 1)
const uint8_t *dp_cur = dp_ring[0];
uint32_t dp_underruns;
uint8_t dp_len_snap[3];
// In RAM, like everything the bus path reads: a flash (XIP) cache miss would make the read late.
uint8_t __not_in_flash("dp_id") dp_id[0x30] = { 'A', '2', 'D', '3' };

static uint8_t page[A2PC_FRAME];
static a2pc_t dec;
static bool have;                 // dec holds a checked clip
static bool checking;             // a CRC check is under way
static uint32_t check_pos, check_crc, want_crc;
static uint32_t seen_req, wr;
static uint32_t check_gen;        // the upload being checked or decoded (its dp_up_gen)

// Publish Core 0's verdict on the upload being checked or decoded: its status, frame count and stream
// length. Core 1 may begin a new upload at any moment (a host retrying, say); a verdict on the old one
// must not overwrite the new one's "receiving", or its bytes would be dropped. So the verdict stands
// only if no upload has begun since (dp_up_gen unchanged), checked again after storing it: a begin
// that lands in between is undone at once. With interrupts off this takes a few dozen cycles, while
// the Apple II needs microseconds between a begin and its first byte; it runs from RAM, so a flash
// cache miss can't stretch that. If something did stretch it (bus contention, say), a first byte
// arriving while the verdict is up would be dropped; the upload then starts "2PC" instead of "A2PC",
// the header check reports BAD and the host sends it again: a retry, never a wrong clip.
// Returns whether the verdict stands.
static bool __noinline __not_in_flash_func(publish)(uint32_t state, uint32_t nframes, uint32_t slen) {
    HOOK(1);
    uint32_t irq = save_and_disable_interrupts();
    bool stands = dp_up_gen == check_gen;
    if (stands) {
        HOOK(2);
        dp_nframes = nframes;
        dp_slen = slen;
        __dmb();
        dp_up_state = state;
        __dmb();
        if (dp_up_gen != check_gen) {
            stands = false;
            dp_nframes = 0;
            dp_slen = 0;
            __dmb();
            dp_up_state = DP_UP_RECEIVING;
        }
    }
    restore_interrupts(irq);
    return stands;
}

void dp_task(void) {
    uint32_t st = dp_up_state;
    if (st == DP_UP_RECEIVING || st == DP_UP_TOO_BIG) {
        have = false;                           // Core 1 is overwriting the clip buffer: hands off
        checking = false;
    } else if (st == DP_UP_CHECKING) {
        if (!checking) {
            have = false;
            memset(page, 0, sizeof page);
            wr = 0;
            dp_ring_wr = 0;
            HOOK(3);
            __dmb();                            // (Core 1 stores dp_commit_gen before CHECKING)
            check_gen = dp_commit_gen;          // the upload this check is for, whatever began since
            if (a2pc_header(&dec, dp_clipbuf, dp_up_len, &want_crc)) {
                checking = true;
                check_pos = 0;
                check_crc = 0xFFFFFFFFu;
            } else if (publish(DP_UP_BAD, 0, 0)) {
                printf("[DP] clip: %lu bytes, BAD header\n", (unsigned long)dp_up_len);
            }
            return;
        }
        uint32_t n = dec.length - check_pos;
        if (n > DP_CRC_STEP) {
            n = DP_CRC_STEP;
        }
        check_crc = a2pc_crc32_update(check_crc, dec.payload + check_pos, n);
        check_pos += n;
        if (check_pos < dec.length) {
            return;
        }
        checking = false;
        bool ok = ~check_crc == want_crc;
        if (!publish(ok ? DP_UP_OK : DP_UP_BAD, ok ? dec.frames : 0, ok ? dec.length : 0)) {
            return;                                 // a new upload has begun: this result is void
        }
        have = ok && dec.version == 1;              // version 2: the Apple II decodes it from the stream
        printf("[DP] clip v%u: %lu bytes, %s, %lu frames\n", dec.version, (unsigned long)dp_up_len,
               ok ? "OK" : "BAD CRC", (unsigned long)(ok ? dec.frames : 0));
        return;
    }

    uint32_t req = dp_ring_req;
    if (req != seen_req) {                      // restart: from frame 0 again
        seen_req = req;
        if (have) {
            dec.pos = 0;
            dec.frame = 0;
            memset(page, 0, sizeof page);
        }
        wr = 0;
        dp_ring_wr = 0;
        __dmb();
        dp_ring_ack = req;
    }
    // a whole frame (8 blocks) at a time, while 8 slots are free: Core 1 serves block dp_rd
    if (have && dp_nframes && dp_ring_ack == dp_ring_req && wr + 8 <= dp_rd + DP_RING_BLOCKS) {
        bool wrapped;
        if (!a2pc_next(&dec, page, &wrapped)) {
            have = false;
            HOOK(4);
            publish(DP_UP_BAD, 0, 0);
            return;
        }
        for (uint32_t b = 0; b < 8; b++) {
            memcpy(dp_ring[(wr + b) % DP_RING_BLOCKS], page + b * DP_BLOCK, DP_BLOCK);
        }
        __dmb();
        wr += 8;
        dp_ring_wr = wr;
    }
}
