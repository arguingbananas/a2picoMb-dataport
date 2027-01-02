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
#if A2PICOMB_WIFI
volatile uint32_t dp_net_req, dp_net_gen, dp_net_len, dp_live_wr;
volatile bool dp_live, dp_net_live;
#endif
const uint8_t *dp_cur = dp_ring[0];
volatile bool dp_programs_shown;
// In RAM: the window is read by DMA, and flash can't be read while it is written. DP_BLOCK as for the ring.
uint8_t __not_in_flash("dp_programs") dp_programs[DP_PROGRAM_BLOCKS * DP_BLOCK] __attribute__((aligned(DP_BLOCK))) = {
    DP_PROGRAMS_BYTES
#if A2PICOMB_WIFI
    DP_PROGRAMS_WIFI_BYTES
#endif
};
uint32_t dp_underruns;
uint8_t dp_len_snap[3];
// In RAM, like everything the bus path reads: a flash (XIP) cache miss would make the read late.
#ifndef A2PICOMB_RELEASE
#define A2PICOMB_RELEASE "unknown"          // CMakeLists.txt gives it
#endif
_Static_assert(sizeof(struct dp_info) == 0x30, "$Cn10-$Cn3F");
_Static_assert(sizeof(A2PICOMB_RELEASE) <= sizeof(((struct dp_info *)0)->version), "A2PICOMB_RELEASE: 31 characters at most");
struct dp_info __not_in_flash("dp_info") dp_info = {
    .id = { 'A', '2', 'D', '3' },
    .list = 1,
    .features = DP_FEATURE_PROGRAMS
#if A2PICOMB_WIFI
        | DP_FEATURE_WIFI | DP_FEATURE_COMMANDS
#endif
#if A2PICOMB_OTA
        | DP_FEATURE_UPDATES
#endif
#if A2PICOMB_CRASH_REPORT
        | DP_FEATURE_CRASH
#endif
    ,
    .clip_kb = { (DP_CLIP_MAX / 1024) & 0xFF, (DP_CLIP_MAX / 1024) >> 8 },
#if A2PICOMB_OTA
    .update = { PICO_CRT0_VERSION_MINOR & 0xFF, PICO_CRT0_VERSION_MINOR >> 8 },
#endif
    .version = A2PICOMB_RELEASE,
};

#if A2PICOMB_WIFI
// Core 1: beginning and ending a network upload (dp_net_step()), as dp_begin() and dp_commit() do for
// the 6502. An Apple II read that arrives meanwhile waits for the piece under way, so there are many
// small ones, each its own function, none longer than a timer's time-out (tests/timing/read_latency.py
// measures them). The 6502 can see the data port between two of them: from the first on in state
// DP_UP_NET, and with no clip from the second. If the 6502 begins an upload of its own in between, that
// one takes over and the rest is dropped (dp_net_ours()). In RAM, like all that Core 1 runs.
#define NET_PIECE(name) static void __not_in_flash_func(name)(void)

static __always_inline void net_next(uint32_t req) {    // DP_REQ_NONE: done, Core 0 goes on
    __dmb();
    dp_net_req = req;
}

static __always_inline bool net_ours(void) {
    if (dp_up_gen == dp_net_gen) {
        return true;
    }
    net_next(DP_REQ_NONE);
    return false;
}

NET_PIECE(net_begin) {
    uint32_t gen = dp_up_gen + 1;
    dp_up_gen = gen;                        // (Core 0 drops any verdict on the last upload;
    __dmb();                                //  seen before the state changes)
    dp_net_gen = gen;
    dp_up_state = DP_UP_NET;
    net_next(DP_REQ_BEGIN_2);
}
NET_PIECE(net_begin_2) {
    if (net_ours()) {
        dp_nframes = 0;
        dp_slen = 0;
        dp_live = false;
        net_next(DP_REQ_BEGIN_3);
    }
}
NET_PIECE(net_begin_3) {
    if (net_ours()) {
        dp_spos = 0;
        dp_rd = 0;
        dp_up_len = 0;
        net_next(DP_REQ_BEGIN_4);
    }
}
NET_PIECE(net_begin_4) {
    if (net_ours()) {
        if (!dp_programs_shown) {
            dp_cur = dp_ring[0];
        }
        net_next(DP_REQ_BEGIN_5);
    }
}
NET_PIECE(net_begin_5) {                    // (right whoever's upload it is)
    dp_window_sync();
    net_next(dp_net_live ? DP_REQ_LIVE : DP_REQ_NONE);
}
NET_PIECE(net_live) {
    if (net_ours()) {
        dp_live_wr = 0;                     // (not before: $C0n7 would count from it in the last stream)
        dp_live = true;                     // (before dp_slen, which alone would mean a clip: 255 pages)
        net_next(DP_REQ_LIVE_2);
    }
}
NET_PIECE(net_live_2) {
    if (net_ours()) {
        dp_slen = DP_LIVE_RING;
        dp_up_state = DP_UP_LIVE;
        net_next(DP_REQ_NONE);
    }
}
NET_PIECE(net_commit) {
    if (net_ours()) {
        if (dp_net_live) {
            dp_up_state = DP_UP_LIVE_END;
            net_next(DP_REQ_NONE);
        } else {
            dp_up_len = dp_net_len;
            net_next(DP_REQ_COMMIT_2);
        }
    }
}
NET_PIECE(net_commit_2) {
    if (net_ours()) {
        dp_commit();
        net_next(DP_REQ_NONE);
    }
}
NET_PIECE(net_abort) {                      // What has come in of a live stream can still be read: the
    if (net_ours()) {                       // 6502 may be in the middle of pages $C0n7 told it of
        dp_up_state = DP_UP_BAD;
        net_next(DP_REQ_NONE);
    }
}

void (*const __not_in_flash("dp_net_pieces") dp_net_pieces[])(void) = {
    [DP_REQ_BEGIN] = net_begin, [DP_REQ_BEGIN_2] = net_begin_2, [DP_REQ_BEGIN_3] = net_begin_3,
    [DP_REQ_BEGIN_4] = net_begin_4, [DP_REQ_BEGIN_5] = net_begin_5,
    [DP_REQ_LIVE] = net_live, [DP_REQ_LIVE_2] = net_live_2,
    [DP_REQ_COMMIT] = net_commit, [DP_REQ_COMMIT_2] = net_commit_2, [DP_REQ_ABORT] = net_abort,
};

uint32_t __noinline __not_in_flash_func(dp_pages)(void) {
    if (!dp_live) {
        return dp_slen ? 255 : 0;
    }
    int32_t n = (int32_t)(dp_live_wr - dp_spos);
    if (n < 0) {
        n += DP_LIVE_RING;
    }
    return n >= 0xFF00 ? 255 : (uint32_t)n >> 8;
}
#endif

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
#if A2PICOMB_WIFI
    if (dp_net_req != DP_REQ_NONE) {            // Core 1 is about to begin or end a network upload
        return;                                 // (microseconds): so publish() never meets one
    }
#endif
    uint32_t st = dp_up_state;
    if (st == DP_UP_RECEIVING || st >= DP_UP_TOO_BIG) {     // (or from the network, or live)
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
