/*
 * Data port, alongside the Mockingboard (from a2pico-dataport, MIT): the card holds an uploaded
 * clip and hands it to the 6502 a kilobyte at a time through its $C800 window.
 *
 * The Mockingboard keeps $Cn00-$CnFF. The data port uses the rest of the slot:
 *   $Cn10-$Cn3F  read: "A2D3" at $Cn10, then what this firmware is and can do (struct dp_info below;
 *                zeros up to 2026-12-11-dp4). Any access to this range claims $C800 for
 *                the card; $CFFF releases it. (In the stand-alone data port any $CnXX access
 *                claimed it; here Mockingboard accesses must not, or music would put the card on
 *                $C800 while another card's ROM, such as the Super Serial Card's, is there.)
 *   $Cn3F        any access claims $C800 for the card's own Apple II programs instead of the clip (dp_programs.h,
 *                tools/dpboot.s): $C0n0 then goes to their next KB and $C0n1 to the first, and the clip stays
 *                where it is. Until $CFFF, a Ctrl-Reset, or a claim through another address
 *   $C800-$CBFF  read: the current 1 KB block (while claimed)
 *   $C0n0        write: next block (if ready; else counted as an underrun)
 *   $C0n1        write: restart the clip from block 0 (poll $C0n2 until ready)
 *   $C0n2        read: 1 when the current block is ready
 *   $C0n3/4      read: frames in the clip, low/high (0: no clip)
 *   $C0n5/6      read: underruns so far, low/high
 *   $C0n8        write: the next byte of an upload
 *   $C0n9        write: 1 = begin an upload (stops playback and rewinds the window and the stream),
 *                2 = commit it (Core 0 checks it)
 *   $C0nA        read: upload status: 0 no clip, 1 receiving, 2 checking, 3 clip OK, 4 clip bad,
 *                5 upload too big; in Wi-Fi builds also 6 receiving over Wi-Fi, 7 live stream,
 *                8 live stream, all of it received
 *   $C0n7        read (Wi-Fi builds): 256-byte pages the stream can give now, up to 255. Always 255
 *                with a checked clip; in a live stream, read this many pages from $C0nE at most and
 *                look again. 0 in state 8: the end; 0 in state 4: broken off
 *   $C0n8/9      read, $C0nC/D write (Wi-Fi builds): commands from the Apple II, see dp_cmd.h
 *   $C0nB/C/D    read: bytes received so far (24-bit, little-endian; $C0nB latches)
 *   $C0nE        read: the next byte of the checked clip's payload (a byte stream, wrapping at the
 *                end; meaningless while there is none), for players that decode on the Apple II
 *   $C0nF        write: rewind the stream to the payload's first byte
 *
 * Version 1 clips are decoded here into the ring for the window; version 2 clips (a2pd.py: decoded by
 * the Apple II from the stream) are only checked.
 * Core 1 (board.c) serves these from RAM through the inline functions below; Core 0 (dataport.c)
 * checks an upload and decodes the clip into the ring ahead of the player.
 * SPDX-License-Identifier: MIT
 */
#ifndef DATAPORT_H
#define DATAPORT_H

#include <stdbool.h>
#include <stdint.h>
#include <a2pico.h>
#include <hardware/sync.h>
#include "dp_programs.h"
#if A2PICOMB_DMA_WINDOW
#include "dp_window.h"
#endif
#if A2PICOMB_WIFI
#include "dp_cmd.h"
#endif

#define DP_BLOCK 1024                       // $C800-$CBFF: clear of $CFFF, which releases the window
#define DP_RING_BLOCKS 64                   // 64 KB of RAM: 8 frames ahead
#define DP_CLIP_MAX (320 * 1024)            // the largest a2pc clip an upload can hold
enum { DP_UP_NONE, DP_UP_RECEIVING, DP_UP_CHECKING, DP_UP_OK, DP_UP_BAD, DP_UP_TOO_BIG,
       DP_UP_NET, DP_UP_LIVE, DP_UP_LIVE_END };     // the last three: Wi-Fi builds only

extern uint8_t dp_ring[DP_RING_BLOCKS][DP_BLOCK];
extern uint8_t dp_clipbuf[DP_CLIP_MAX];
extern volatile uint32_t dp_ring_wr, dp_ring_ack, dp_ring_req, dp_nframes, dp_up_len, dp_up_state;
extern volatile uint32_t dp_up_gen;           // uploads begun (Core 1 counts; Core 0 compares)
extern volatile uint32_t dp_commit_gen;       // dp_up_gen of the last committed upload (Core 1 writes)
extern volatile uint32_t dp_rd;
extern volatile uint32_t dp_slen;           // stream length: the checked clip's payload, or 0 (Core 0 writes)
extern uint32_t dp_spos;                    // stream position (Core 1)
extern volatile bool dp_active;
extern const uint8_t *dp_cur;               // what $C800 shows: block dp_rd of the ring, or a KB of the programs
extern volatile bool dp_programs_shown;     // the latter
extern uint32_t dp_underruns;
extern uint8_t dp_len_snap[3];

// $Cn10-$Cn3F. Programs look at list first: 0 means a firmware from before the rest of it. Later firmware
// may use more feature bits and the spare bytes, and counts list up only if what is here changes its meaning.
enum { DP_FEATURE_WIFI = 1,                 // uploads over Wi-Fi and live streams: $C0n7, states 6-8
       DP_FEATURE_UPDATES = 2,              // signed firmware updates over Wi-Fi
       DP_FEATURE_CRASH = 4,                // crash report
       DP_FEATURE_COMMANDS = 8,             // commands from the Apple II (dp_cmd.h): its Wi-Fi network
       DP_FEATURE_PROGRAMS = 32 };          // Apple II programs on the card, started through $Cn3F
struct dp_info {
    char id[4];                             // $Cn10 "A2D3"
    uint8_t list;                           // $Cn14 1
    uint8_t features;                       // $Cn15 DP_FEATURE_*: what is built in, not whether it is set up
    uint8_t clip_kb[2];                     // $Cn16 the largest clip, in KB, low byte first
    uint8_t update[2];                      // $Cn18 the version updates go by, low byte first; 0 without them
    uint8_t spare[6];                       // $Cn1A 0
    char version[32];                       // $Cn20 the firmware's version: ASCII, with a 0 after it
};
extern struct dp_info dp_info;

// The Apple II programs on the card, as $C800 shows them: whole KBs, so that it never shows what is next in RAM
#if A2PICOMB_WIFI
#define DP_PROGRAM_BLOCKS ((DP_PROGRAMS_BASE + DP_PROGRAMS_WIFI + DP_BLOCK - 1) / DP_BLOCK)
#else
#define DP_PROGRAM_BLOCKS ((DP_PROGRAMS_BASE + DP_BLOCK - 1) / DP_BLOCK)
#endif
extern uint8_t dp_programs[DP_PROGRAM_BLOCKS * DP_BLOCK];

void dp_task(void);                         // Core 0: call from the main loop

#if A2PICOMB_WIFI
// A live stream: the clip buffer as a ring behind $C0nE, filled by Core 0 as the network brings it.
#define DP_LIVE_RING (DP_CLIP_MAX - 4096)   // whole pages, and room for the header $C0nE skips
// Core 1 owns the upload state, the stream position and the window, so Core 0 (dp_net.c) asks it to
// begin and end a network upload rather than change them under it. One request at a time.
enum { DP_REQ_NONE, DP_REQ_BEGIN, DP_REQ_COMMIT, DP_REQ_ABORT,      // and Core 1's own next pieces:
       DP_REQ_BEGIN_2, DP_REQ_BEGIN_3, DP_REQ_BEGIN_4, DP_REQ_BEGIN_5, DP_REQ_LIVE, DP_REQ_LIVE_2, DP_REQ_COMMIT_2 };
extern volatile uint32_t dp_net_req;        // Core 0 sets it; Core 1 does it, in pieces, and clears it
extern volatile bool dp_net_live;           // the upload is a live stream (Core 0, before DP_REQ_BEGIN)
extern volatile uint32_t dp_net_gen;        // dp_up_gen of the network's upload (Core 1 writes)
extern volatile uint32_t dp_net_len;        // bytes of it, for DP_REQ_COMMIT (Core 0 writes)
extern volatile uint32_t dp_live_wr;        // where the next live byte goes in the ring (Core 0; Core 1 zeroes it)
extern volatile bool dp_live;               // the stream is live (Core 1 writes)
#endif

// ---- Core 1 ----

static __always_inline bool dp_ready(void) {
    return dp_nframes && dp_ring_ack == dp_ring_req && dp_rd < dp_ring_wr;
}

// Core 1, after anything that can change dp_active or dp_cur: tell the DMA window which block to show
// (the ring is 1 KB aligned, so a block's address >> 10 is its base), or that the window isn't ours.
static __always_inline void dp_window_sync(void) {
#if A2PICOMB_DMA_WINDOW
    dpw_set(dp_active ? (uint32_t)dp_cur >> 10 : 0);
#endif
}

// $C800-$CFFE read (addr = A0-A11). With the DMA window, $C800-$CBFF is answered by DMA, and
// Core 1 must not answer it as well (a second byte would be driven on a later select); on a board
// without ENBL (dpw_check_board) Core 1 answers the whole window again.
static __always_inline void dp_window_read(uint32_t addr) {
#if A2PICOMB_DMA_WINDOW
    if (!(addr & dpw_core1_mask)) {         // $C800-$CBFF, unless this board has no ENBL
        return;
    }
#endif
    if (dp_active) {
        a2pico_putdata(dp_cur[addr & (DP_BLOCK - 1)]);
    }
}

// $Cn10-$Cn3F (offset = A0-A7): serve the ID and the list, claim the window
static __always_inline void dp_id_access(uint32_t offset, bool read) {
    if (read) {
        a2pico_putdata(((const uint8_t *)&dp_info)[(offset - 0x10) & 0x3F]);
    } else {
        a2pico_getdata();
    }
    dp_programs_shown = offset == 0x3F;
    dp_cur = offset == 0x3F ? dp_programs : dp_ring[dp_rd % DP_RING_BLOCKS];
    dp_active = true;
    dp_window_sync();
}

// Begin an upload from the 6502 (dataport.c's net_begin() does the same for one from the network, in pieces)
static __always_inline void dp_begin(void) {
    dp_up_gen++;                            // (so Core 0 drops any verdict on the last upload;
    __dmb();                                //  seen before the state below changes)
    dp_nframes = 0;
    dp_slen = 0;
    dp_spos = 0;
#if A2PICOMB_WIFI
    dp_live = false;
#endif
    dp_rd = 0;                              // the window starts at block 0 of the new clip
    if (!dp_programs_shown) {
        dp_cur = dp_ring[0];                // (Core 0 refills the ring from 0 once checked)
    }
    dp_up_len = 0;
    dp_up_state = DP_UP_RECEIVING;
}

static __always_inline void dp_commit(void) {
    dp_commit_gen = dp_up_gen;              // which upload Core 0 is to check (a later begin
    __dmb();                                //  can't change this, only dp_up_gen)
    dp_up_state = DP_UP_CHECKING;           // Core 0 checks it and sets OK or BAD
}

#if A2PICOMB_WIFI
// Do a piece of what the network asked for, between bus accesses (board.c's idle loop). Returns whether there
// was anything. The work itself is out of line (dataport.c), so the idle loop only gains the look.
extern void (*const dp_net_pieces[])(void);
static __always_inline bool dp_net_step(void) {
    uint32_t req = dp_net_req;
    if (__builtin_expect(req == DP_REQ_NONE, 1)) {
        return false;
    }
    dp_net_pieces[req]();
    return true;
}

// Whole pages that can be read from $C0nE now, up to 255 (out of line: a player asks once a page)
uint32_t dp_pages(void);
#endif

// $C0n0-$C0nF read. $C0nE first: it is the hot path of a player that decodes on the Apple II.
static __always_inline void dp_devsel_read(uint32_t reg) {
    if (reg == 0xE) {
        uint32_t pos = dp_spos;
        a2pico_putdata(dp_clipbuf[16 + pos]);               // 16: the a2pc header
        if (++pos >= dp_slen) {                             // (no clip: dp_slen 0, so position 0)
            pos = 0;
        }
        dp_spos = pos;
        return;
    }
    switch (reg) {
        case 0x2: a2pico_putdata(dp_ready()); break;
        case 0x3: a2pico_putdata(dp_nframes & 0xFF); break;
        case 0x4: a2pico_putdata((dp_nframes >> 8) & 0xFF); break;
        case 0x5: a2pico_putdata(dp_underruns & 0xFF); break;
        case 0x6: a2pico_putdata((dp_underruns >> 8) & 0xFF); break;
#if A2PICOMB_WIFI
        case 0x7: a2pico_putdata(dp_pages()); break;
        case 0x8: case 0x9: a2pico_putdata(dp_cmd_read(reg)); break;
#endif
        case 0xA: a2pico_putdata(dp_up_state); break;
        case 0xB:
            dp_len_snap[0] = dp_up_len; dp_len_snap[1] = dp_up_len >> 8; dp_len_snap[2] = dp_up_len >> 16;
            a2pico_putdata(dp_len_snap[0]);
            break;
        case 0xC: a2pico_putdata(dp_len_snap[1]); break;
        case 0xD: a2pico_putdata(dp_len_snap[2]); break;
    }
}

// $C0n0-$C0nF write (the data is already taken from the bus)
static __always_inline void dp_devsel_write(uint32_t reg, uint32_t data) {
    switch (reg) {
        case 0x0:
            if (dp_programs_shown) {
                if (dp_cur < dp_programs + (DP_PROGRAM_BLOCKS - 1) * DP_BLOCK) {
                    dp_cur += DP_BLOCK;
                }
            } else if (dp_ring_ack == dp_ring_req && dp_rd + 1 < dp_ring_wr) {
                dp_rd++;
                dp_cur = dp_ring[dp_rd % DP_RING_BLOCKS];
            } else {
                dp_underruns++;
            }
            break;
        case 0x1:
            if (dp_programs_shown) {
                dp_cur = dp_programs;
                break;
            }
            dp_rd = 0;
            dp_cur = dp_ring[0];
            dp_ring_req++;
            break;
        case 0x8:
            if (dp_up_state == DP_UP_RECEIVING) {
                if (dp_up_len < DP_CLIP_MAX) {
                    dp_clipbuf[dp_up_len++] = data;
                } else {
                    dp_up_state = DP_UP_TOO_BIG;
                }
            }
            break;
        case 0x9:
            if ((data & 0xFF) == 1) {               // begin: Core 0 stops decoding first
                dp_begin();
            } else if ((data & 0xFF) == 2 && dp_up_state == DP_UP_RECEIVING) {
                dp_commit();
            }
            break;
#if A2PICOMB_WIFI
        case 0xC: case 0xD: dp_cmd_write(reg, data); break;
#endif
        case 0xF:
#if A2PICOMB_WIFI
            if (dp_live) {                          // a live stream can't go back
                break;
            }
#endif
            dp_spos = 0;
            break;
    }
}

#endif
