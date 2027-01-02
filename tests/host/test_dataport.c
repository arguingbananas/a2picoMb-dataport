/*
 * Host tests for the data port (dataport/): the clip decoder (clipdec.c), and the two cores' sides
 * driven the way the Apple II and the main loop drive them: Core 1's register handlers
 * (dataport.h) and Core 0's dp_task() (dataport.c), one thread taking turns.
 *   make -C tests/host
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "clipdec.h"
#include "dataport.h"

uint32_t dp_test_bus;
static int checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- making clips ----

#define NFRAMES 5
static uint8_t frames[NFRAMES][A2PC_FRAME];

static void make_frames(void) {
    uint32_t x = 12345;
    for (int f = 0; f < NFRAMES; f++) {
        if (f) memcpy(frames[f], frames[f - 1], A2PC_FRAME);
        for (int k = 0; k < 600 + 400 * f; k++) {             // changes in scattered bytes and runs
            x = x * 1103515245u + 12345u;
            uint32_t at = (x >> 8) % A2PC_FRAME, len = 1 + (x >> 24) % 40;
            for (uint32_t i = at; i < at + len && i < A2PC_FRAME; i++) frames[f][i] = (uint8_t)(x >> (i % 24));
        }
    }
}

static void le32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static void put_header(uint8_t *clip, int version, uint32_t nframes, uint32_t length) {
    memcpy(clip, "A2PC", 4);
    clip[4] = version; clip[5] = 0; clip[6] = nframes; clip[7] = nframes >> 8;
    le32(clip + 8, length);
    le32(clip + 12, a2pc_crc32(clip + A2PC_HEADER, length));
}

// A version 1 clip: each frame XORed with the one before (zeros before frame 0), as skip tokens
// ($80-$FF: skip 1-128 bytes) and runs ($00-$7F: the next 1-128 bytes XOR these).
static size_t make_v1(uint8_t *clip) {
    static uint8_t zero[A2PC_FRAME];
    size_t pos = A2PC_HEADER;
    for (int f = 0; f < NFRAMES; f++) {
        const uint8_t *prev = f ? frames[f - 1] : zero;
        uint32_t i = 0;
        while (i < A2PC_FRAME) {
            uint32_t n = 0;
            while (i + n < A2PC_FRAME && n < 128 && frames[f][i + n] == prev[i + n]) n++;
            if (n) { clip[pos++] = 0x7F + n; i += n; continue; }
            while (i + n < A2PC_FRAME && n < 128 && (frames[f][i + n] != prev[i + n] || n < 4)) n++;
            clip[pos++] = n - 1;
            for (uint32_t k = 0; k < n; k++) clip[pos++] = frames[f][i + k] ^ prev[i + k];
            i += n;
        }
    }
    put_header(clip, 1, NFRAMES, pos - A2PC_HEADER);
    return pos;
}

// A version 2 clip: the card only checks it and streams the payload (the Apple II decodes it).
static size_t make_v2(uint8_t *clip, uint32_t length) {
    for (uint32_t i = 0; i < length; i++) clip[A2PC_HEADER + i] = (uint8_t)(i * 7 + (i >> 8));
    put_header(clip, 2, 319, length);
    return A2PC_HEADER + length;
}

// ---- the Apple II's side ----

static uint8_t rd(uint32_t reg) { dp_test_bus = 0xEE; dp_devsel_read(reg); return dp_test_bus; }
static void wr(uint32_t reg, uint8_t v) { dp_devsel_write(reg, v); }

// Upload over the bus as dpload does, then run Core 0 until it has checked the clip.
// Returns the upload status and the number of dp_task() calls the check took.
static uint8_t upload(const uint8_t *clip, size_t n, int *calls) {
    wr(9, 1);
    for (size_t i = 0; i < n; i++) wr(8, clip[i]);
    wr(9, 2);
    int c = 0;
    while (rd(0xA) == DP_UP_CHECKING && c < 10000) { dp_task(); c++; }
    if (calls) *calls = c;
    return rd(0xA);
}

// Core 1 acting in the middle of Core 0's work: dataport.c calls this at its HOOK() points.
static int begin_at_hook;                   // the hook at which the Apple II begins a new upload
void dp_test_hook(int where) {
    if (where == begin_at_hook) {
        begin_at_hook = 0;
        wr(9, 1);
    }
}

// ---- tests ----

static void test_crc(void) {
    CHECK(a2pc_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u, "CRC-32 check value");
    static uint8_t buf[10000];
    for (int i = 0; i < 10000; i++) buf[i] = (uint8_t)(i * 31 + 7);
    uint32_t c = 0xFFFFFFFFu;
    for (int i = 0; i < 10000; i += 4096) c = a2pc_crc32_update(c, buf + i, i + 4096 <= 10000 ? 4096 : 10000 - i);
    CHECK(~c == a2pc_crc32(buf, 10000), "a CRC in 4 KB pieces equals the CRC in one go");
}

static void test_header(void) {
    static uint8_t clip[A2PC_HEADER + 100];
    a2pc_t d; uint32_t crc;
    make_v2(clip, 100);
    CHECK(a2pc_header(&d, clip, sizeof clip, &crc) && d.version == 2 && d.frames == 319 && d.length == 100
          && crc == a2pc_crc32(clip + A2PC_HEADER, 100), "version 2 header accepted");
    clip[4] = 1;
    CHECK(a2pc_header(&d, clip, sizeof clip, &crc) && d.version == 1, "version 1 header accepted");
    clip[4] = 3;
    CHECK(!a2pc_header(&d, clip, sizeof clip, &crc), "version 3 refused");
    clip[4] = 2; clip[0] = 'X';
    CHECK(!a2pc_header(&d, clip, sizeof clip, &crc), "wrong magic refused");
    clip[0] = 'A';
    CHECK(!a2pc_header(&d, clip, sizeof clip - 1, &crc), "payload longer than the upload refused");
    CHECK(!a2pc_header(&d, clip, A2PC_HEADER - 1, &crc), "upload shorter than a header refused");
    clip[6] = clip[7] = 0;
    CHECK(!a2pc_header(&d, clip, sizeof clip, &crc), "zero frames refused");
}

static void test_decoder(void) {
    static uint8_t clip[NFRAMES * (A2PC_FRAME + A2PC_FRAME / 64) + A2PC_HEADER];
    static uint8_t page[A2PC_FRAME];
    size_t n = make_v1(clip);
    a2pc_t d; bool wrapped;
    CHECK(a2pc_open(&d, clip, n), "a2pc_open accepts a good version 1 clip");
    memset(page, 0, sizeof page);
    int bad = 0, wrap_bad = 0;
    for (int f = 0; f < 2 * NFRAMES; f++) {                  // twice: the loop must restart cleanly
        if (!a2pc_next(&d, page, &wrapped)) { bad = 99; break; }
        wrap_bad += wrapped != (f == NFRAMES);
        bad += memcmp(page, frames[f % NFRAMES], A2PC_FRAME) != 0;
    }
    CHECK(bad == 0 && wrap_bad == 0, "every frame decodes exactly, twice through (%d wrong, %d wrap flags wrong)",
          bad, wrap_bad);
    clip[A2PC_HEADER + 100] ^= 1;
    CHECK(!a2pc_open(&d, clip, n), "a damaged clip is refused (CRC)");
    clip[A2PC_HEADER + 100] ^= 1;
    CHECK(!a2pc_open(&d, clip, n - 1), "a short clip is refused");
    static uint8_t v2[A2PC_HEADER + 64];
    make_v2(v2, 64);
    CHECK(!a2pc_open(&d, v2, sizeof v2), "a2pc_open refuses version 2 (not for the card to decode)");

    // malformed frames: decoding stops instead of writing past the page or reading past the payload
    static uint8_t bad1[A2PC_HEADER + 200];
    uint32_t p = A2PC_HEADER;
    for (int k = 0; k < 63; k++) bad1[p++] = 0xFF;           // skip 63 x 128 = 8064 bytes
    bad1[p++] = 0x7F;                                         // then a 128-byte run: reaches 8192, fine...
    p += 128 - 1;
    bad1[p - 1] = 0;
    put_header(bad1, 1, 1, p - A2PC_HEADER);                  // ...but the run is one byte short
    CHECK(a2pc_open(&d, bad1, p) && !a2pc_next(&d, page, &wrapped), "a run past the payload's end is refused");
    p = A2PC_HEADER;
    for (int k = 0; k < 63; k++) bad1[p++] = 0xFF;
    bad1[p++] = 0xFE;                                         // skip 127: at 8191
    bad1[p++] = 0x01;                                         // a 2-byte run would cross the page end
    bad1[p++] = 1; bad1[p++] = 2;
    put_header(bad1, 1, 1, p - A2PC_HEADER);
    static struct { uint8_t page[A2PC_FRAME]; uint8_t guard[16]; } g;   // nothing may land in guard
    memset(&g, 0, sizeof g);
    CHECK(a2pc_open(&d, bad1, p) && !a2pc_next(&d, g.page, &wrapped), "a run past the page's end is refused");
    int touched = 0;
    for (int k = 0; k < 16; k++) touched += g.guard[k] != 0;
    CHECK(touched == 0, "...without writing past the page (%d guard bytes changed)", touched);
}

static void test_id(void) {
    dp_active = false;
    dp_test_bus = 0; dp_id_access(0x10, true);
    uint8_t a = dp_test_bus;
    dp_id_access(0x11, true); uint8_t b = dp_test_bus;
    dp_id_access(0x12, true); uint8_t c = dp_test_bus;
    dp_id_access(0x13, true); uint8_t e = dp_test_bus;
    CHECK(a == 'A' && b == '2' && c == 'D' && e == '3' && dp_active, "$Cn10 reads A2D3 and claims the window");
    uint8_t list[0x30];
    for (uint32_t i = 0; i < sizeof list; i++) {
        dp_id_access(0x10 + i, true);
        list[i] = dp_test_bus;
    }
    CHECK(list[4] == 1 && list[5] == DP_FEATURE_PROGRAMS, "$Cn14: the list, and only the programs in a plain build");
    CHECK((list[6] | list[7] << 8) * 1024 == DP_CLIP_MAX, "$Cn16: the largest clip, %d KB", list[6] | list[7] << 8);
    int spare = 0;
    for (int i = 8; i < 0x10; i++) spare |= list[i];
    CHECK(spare == 0, "$Cn18: no update version, and zeros");
    CHECK(strcmp((char *)list + 0x10, "1.2-test") == 0 && list[0x2F] == 0, "$Cn20: the version, with a 0 after it");
}

static void test_stream(void) {
    static uint8_t clip[A2PC_HEADER + 10000];
    size_t n = make_v2(clip, 10000);
    int calls;
    uint8_t st = upload(clip, n, &calls);
    CHECK(st == DP_UP_OK, "a version 2 clip is checked OK (status %u)", st);
    CHECK(calls >= 3, "the CRC is checked a piece at a time (%d dp_task calls for 10000 bytes)", calls);
    CHECK(rd(3) == (319 & 0xFF) && rd(4) == (319 >> 8), "frame count registers");
    uint8_t l0 = rd(0xB), l1 = rd(0xC), l2 = rd(0xD);
    CHECK((l0 | l1 << 8 | l2 << 16) == (int)n, "bytes received (latched at $C0nB): %u", l0 | l1 << 8 | l2 << 16);
    int bad = 0;
    for (int i = 0; i < 10000 + 50; i++) bad += rd(0xE) != clip[A2PC_HEADER + i % 10000];
    CHECK(bad == 0, "$C0nE streams the payload and wraps at its end (%d wrong)", bad);
    wr(0xF, 0);
    CHECK(rd(0xE) == clip[A2PC_HEADER] && rd(0xE) == clip[A2PC_HEADER + 1], "$C0nF rewinds the stream");
    for (int k = 0; k < 20; k++) dp_task();
    CHECK(dp_ring_wr == 0, "a version 2 clip isn't decoded into the ring");

    clip[A2PC_HEADER + 5000] ^= 0x40;
    st = upload(clip, n, NULL);
    CHECK(st == DP_UP_BAD && rd(3) == 0 && rd(4) == 0, "a damaged clip is refused (status %u)", st);
    CHECK(rd(0xE) == clip[A2PC_HEADER] && rd(0xE) == clip[A2PC_HEADER], "no stream after a refused clip");
}

static void test_too_big(void) {
    wr(9, 1);
    for (uint32_t i = 0; i < DP_CLIP_MAX; i++) wr(8, 0);
    CHECK(rd(0xA) == DP_UP_RECEIVING, "an upload of DP_CLIP_MAX bytes still fits");
    wr(8, 0);
    CHECK(rd(0xA) == DP_UP_TOO_BIG, "one byte more is refused as too big");
    wr(9, 2);
    dp_task();
    CHECK(rd(0xA) == DP_UP_TOO_BIG, "a too-big upload can't be committed");
}

static void test_window(void) {
    static uint8_t clip[NFRAMES * (A2PC_FRAME + A2PC_FRAME / 64) + A2PC_HEADER];
    size_t n = make_v1(clip);
    uint8_t st = upload(clip, n, NULL);
    CHECK(st == DP_UP_OK, "a version 1 clip is checked OK (status %u)", st);
    wr(1, 0);                                                 // restart from frame 0, as dpplay2 does
    int c = 0;
    while (!rd(2) && c++ < 100) dp_task();
    CHECK(rd(2) == 1, "block 0 becomes ready after a restart");
    dp_id_access(0x10, true);                                 // claim $C800
    int bad = 0, under = 0;
    for (int f = 0; f < NFRAMES + 2; f++) {                   // past the end: the clip loops
        for (int b = 0; b < 8; b++) {
            for (int k = 0; k < 4 && !rd(2); k++) dp_task();
            for (uint32_t a = 0; a < DP_BLOCK; a++) {
                dp_test_bus = 0xEE;
                dp_window_read(a);
                bad += dp_test_bus != frames[f % NFRAMES][b * DP_BLOCK + a];
            }
            uint32_t before = dp_underruns;
            for (int k = 0; k < 4; k++) dp_task();            // Core 0 keeps the ring ahead
            wr(0, 0);                                         // next block
            under += dp_underruns != before;
        }
    }
    CHECK(bad == 0, "the window serves every frame exactly, looping (%d bytes wrong)", bad);
    CHECK(under == 0, "no underruns while Core 0 keeps up (%d)", under);
    for (int k = 0; k < 200; k++) wr(0, 0);                   // the 6502 runs ahead of Core 0
    CHECK(dp_underruns > 0 && rd(5) == (dp_underruns & 0xFF), "stepping past the ring counts underruns");
}

// A new upload starts the window at block 0 again, even for a player that doesn't write $C0n1 first
// (test_window left the read position well into the old clip).
static void test_upload_rewinds(void) {
    static uint8_t clip[NFRAMES * (A2PC_FRAME + A2PC_FRAME / 64) + A2PC_HEADER];
    size_t n = make_v1(clip);
    CHECK(dp_rd > 8, "the window is past block 8 before the new upload (block %u)", (unsigned)dp_rd);
    uint8_t st = upload(clip, n, NULL);
    CHECK(st == DP_UP_OK && dp_rd == 0, "a new upload rewinds the window (status %u, block %u)", st, (unsigned)dp_rd);
    int c = 0;
    while (!rd(2) && c++ < 100) dp_task();
    int bad = 0;
    for (uint32_t a = 0; a < DP_BLOCK; a++) {
        dp_test_bus = 0xEE;
        dp_window_read(a);
        bad += dp_test_bus != frames[0][a];
    }
    CHECK(rd(2) == 1 && bad == 0, "...and serves the new clip's block 0 with no restart (%d bytes wrong)", bad);
}

// The card's own programs through $Cn3F: all of them, without a trace on the clip's place
static uint8_t window(uint32_t a) { dp_test_bus = 0xEE; dp_window_read(a); return dp_test_bus; }
static int differs(const uint8_t *want) {
    int bad = 0;
    for (uint32_t a = 0; a < DP_BLOCK; a++) bad += window(a) != want[a];
    return bad;
}
static void test_programs(void) {
    for (int k = 0; k < 20; k++) dp_task();
    dp_id_access(0x10, true);
    wr(0, 0); wr(0, 0);
    uint32_t block = dp_rd, req = dp_ring_req, under = dp_underruns;
    const uint8_t *clip = dp_ring[block % DP_RING_BLOCKS];
    CHECK(block == 2 && differs(clip) == 0, "the clip's block 2 shows");
    dp_id_access(0x3F, true);
    CHECK(dp_test_bus == 0, "$Cn3F still reads 0");
    int bad = 0;
    for (uint32_t b = 0; b < DP_PROGRAM_BLOCKS; b++) {
        bad += differs(dp_programs + b * DP_BLOCK);
        wr(0, 0);
    }
    CHECK(bad == 0 && dp_programs[0] == 0xA2, "after $Cn3F all %d KB of the programs (%d wrong)", DP_PROGRAM_BLOCKS, bad);
    CHECK(differs(dp_programs + (DP_PROGRAM_BLOCKS - 1) * DP_BLOCK) == 0, "$C0n0 stays on the last one");
    wr(1, 0);
    CHECK(differs(dp_programs) == 0, "$C0n1 goes back to the first");
    CHECK(dp_rd == block && dp_ring_req == req && dp_underruns == under, "the clip's place hasn't moved");
    dp_id_access(0x10, true);
    CHECK(differs(clip) == 0, "a claim through $Cn10 shows the clip again, where it was");
    dp_id_access(0x3F, false);
    CHECK(differs(dp_programs) == 0, "a write to $Cn3F claims them too");
    dp_begin();
    CHECK(dp_programs_shown && differs(dp_programs) == 0, "they stay while an upload begins");
    dp_up_state = DP_UP_NONE;
    dp_id_access(0x11, true);
    CHECK(!dp_programs_shown && differs(dp_ring[0]) == 0, "and then the new clip's first block shows");
}

// A new upload begun while Core 0 finishes checking the last one (a host retrying, say) must not
// be lost: Core 0's result for the old upload must not overwrite the new one's "receiving".
static void test_upload_race(int where) {
    static uint8_t a[A2PC_HEADER + 9000], b[A2PC_HEADER + 7000];
    size_t na = make_v2(a, 9000), nb = make_v2(b, 7000);
    for (size_t i = A2PC_HEADER; i < nb; i++) b[i] ^= 0x5A;
    put_header(b, 2, 100, 7000);
    wr(9, 1);
    for (size_t i = 0; i < na; i++) wr(8, a[i]);
    wr(9, 2);
    begin_at_hook = where;                                    // the new upload begins at this moment
    for (int c = 0; c < 10000 && rd(0xA) == DP_UP_CHECKING; c++) dp_task();
    CHECK(begin_at_hook == 0, "hook %d was reached", where);
    CHECK(rd(0xA) == DP_UP_RECEIVING && rd(3) == 0 && dp_slen == 0,
          "hook %d: the new upload stays receiving, with no clip or stream (status %u, frames %u, stream %u)",
          where, rd(0xA), rd(3), (unsigned)dp_slen);
    for (int k = 0; k < 5; k++) dp_task();                    // Core 0 keeps running meanwhile
    for (size_t i = 0; i < nb; i++) wr(8, b[i]);
    wr(9, 2);
    for (int c = 0; c < 10000 && rd(0xA) == DP_UP_CHECKING; c++) dp_task();
    int bad = 0;
    for (int i = 0; i < 7000; i++) bad += rd(0xE) != b[A2PC_HEADER + i];
    CHECK(rd(0xA) == DP_UP_OK && rd(3) == 100 && bad == 0,
          "hook %d: the new upload is received whole and checked OK (status %u, %d stream bytes wrong)",
          where, rd(0xA), bad);
}

// The same while Core 0 decodes a version 1 clip that turns out malformed (its CRC is right, so only
// the decoder finds it): its BAD verdict must not overwrite a new upload's "receiving" either.
static void test_decode_fail_race(void) {
    static uint8_t clip[A2PC_HEADER + 4];
    clip[A2PC_HEADER] = 0x05;                                 // a 6-byte run with only 3 bytes behind it
    put_header(clip, 1, 1, 4);
    CHECK(upload(clip, sizeof clip, NULL) == DP_UP_OK, "a malformed clip with a right CRC passes the check");
    wr(1, 0);                                                 // restart: Core 0 starts decoding
    begin_at_hook = 4;                                        // the new upload begins as it finds the fault
    for (int c = 0; c < 20 && begin_at_hook; c++) dp_task();
    CHECK(begin_at_hook == 0, "hook 4 was reached");
    CHECK(rd(0xA) == DP_UP_RECEIVING, "the decoder's BAD doesn't overwrite the new upload (status %u)", rd(0xA));
    static uint8_t b[A2PC_HEADER + 3000];
    size_t nb = make_v2(b, 3000);
    for (size_t i = 0; i < nb; i++) wr(8, b[i]);
    wr(9, 2);
    for (int c = 0; c < 10000 && rd(0xA) == DP_UP_CHECKING; c++) dp_task();
    CHECK(rd(0xA) == DP_UP_OK, "and the new upload is checked OK (status %u)", rd(0xA));
}

int main(void) {
    make_frames();
    test_crc();
    test_header();
    test_decoder();
    test_id();
    test_stream();
    test_too_big();
    test_window();
    test_upload_rewinds();
    test_programs();
    test_upload_race(1);                                      // just before Core 0 publishes its verdict
    test_upload_race(2);                                      // after its last look, before it stores it
    test_upload_race(3);                                      // as it starts checking (the header fails)
    test_decode_fail_race();
    printf("data port host tests: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
