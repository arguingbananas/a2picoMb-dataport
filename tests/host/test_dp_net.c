/*
 * Host tests for the data port over the network (dataport/dp_net.c, and Core 1's side of it in
 * dataport.h): the computer's bytes go in by dpn_data() as wifi.c hands them over, in pieces of
 * different sizes, with Core 1's idle step, Core 0's main loop and the 6502 taking turns.
 *   make -C tests/host
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "clipdec.h"
#include "dataport.h"
#include "dp_net.h"
#undef printf                               // (dp_stubs silences the firmware's, not the test's)

uint32_t dp_test_bus;
void dp_test_hook(int where) { (void)where; }
static int checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t rd(uint32_t reg) { dp_test_bus = 0xEE; dp_devsel_read(reg); return dp_test_bus; }
static void wr(uint32_t reg, uint8_t v) { dp_devsel_write(reg, v); }
static void le32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static uint8_t reply[DPN_HEADER];
static bool core1_runs = true;

/* One turn of both cores. True when the card has an answer for the computer. */
static bool turn(void) {
    bool answered = dpn_reply(reply);
    if (core1_runs) dp_net_step();
    dp_task();
    return answered;
}

static void request(uint8_t head[DPN_HEADER], char cmd, uint32_t length) {
    memset(head, 0, DPN_HEADER);
    memcpy(head, "A2DN", 4);
    head[4] = 1; head[5] = cmd;
    le32(head + 8, length);
}

/* The computer sends 'n' bytes in pieces of at most 'piece'; stops early if the card answers. */
static bool send_bytes(const uint8_t *data, uint32_t n, uint32_t piece) {
    uint32_t at = 0;
    for (int idle = 0; at < n && idle < 1000; idle++) {
        uint32_t k = n - at < piece ? n - at : piece;
        uint32_t took = dpn_data(data + at, k);
        CHECK(took <= k, "took %u of %u", took, k);
        at += took;
        if (took) idle = 0;
        if (turn()) return true;
    }
    return false;
}

static bool answer(void) {
    for (int i = 0; i < 1000; i++) if (turn()) return true;
    return false;
}

static uint8_t clip[DP_CLIP_MAX + 100];
static uint32_t make_clip(uint32_t length, uint8_t seed) {        /* version 2: checked and streamed */
    for (uint32_t i = 0; i < length; i++) clip[A2PC_HEADER + i] = (uint8_t)(i * 7 + (i >> 8) + seed);
    memcpy(clip, "A2PC", 4);
    clip[4] = 2; clip[5] = 0; clip[6] = 10; clip[7] = 0;
    le32(clip + 8, length);
    le32(clip + 12, a2pc_crc32(clip + A2PC_HEADER, length));
    return A2PC_HEADER + length;
}

static bool upload(uint32_t n, uint32_t piece) {
    uint8_t head[DPN_HEADER];
    dpn_open();
    request(head, 'U', n);
    bool done = send_bytes(head, DPN_HEADER, piece) || send_bytes(clip, n, piece) || answer();
    return done;
}

static void test_upload(void) {
    static const uint32_t pieces[] = { 1, 7, 1460, 100000 };
    for (int p = 0; p < 4; p++) {
        uint32_t n = make_clip(30000 + p, (uint8_t)p);
        CHECK(upload(n, pieces[p]), "answered (pieces of %u)", pieces[p]);
        CHECK(reply[5] == DPN_OK && reply[6] == DP_UP_OK && get32(reply + 8) == n && get32(reply + 12) == 10,
              "clip OK (result %u state %u %u bytes)", reply[5], reply[6], get32(reply + 8));
        CHECK(!memcmp(reply, "A2DN\1", 5), "the answer's header");
        CHECK(!turn(), "one answer only");
        dpn_close();
        CHECK(!turn() && rd(0xA) == DP_UP_OK && rd(7) == 255, "the clip stays when the computer goes");
        uint32_t count = rd(0xB);                               /* (latches the other two) */
        count |= (uint32_t)rd(0xC) << 8;
        count |= (uint32_t)rd(0xD) << 16;
        CHECK(count == n, "$C0nB-D: the clip's bytes (%u)", count);
        int wrong = 0;
        for (uint32_t i = 0; i < 1000; i++) wrong += rd(0xE) != clip[A2PC_HEADER + i];
        CHECK(!wrong, "$C0nE gives its payload (%d wrong)", wrong);
    }
    uint32_t n = make_clip(DP_CLIP_MAX - A2PC_HEADER, 9);
    CHECK(upload(n, 1460) && reply[5] == DPN_OK, "the largest clip fits");
    dpn_close();
    n = make_clip(5000, 1);
    clip[400] ^= 1;
    CHECK(upload(n, 1460) && reply[5] == DPN_BAD_CLIP && rd(0xA) == DP_UP_BAD, "a damaged clip is refused");
    dpn_close();
}

static void good_clip(void) {
    CHECK(upload(make_clip(3000, 5), 1460) && reply[5] == DPN_OK, "a good clip");
    dpn_close();
    turn();
}

static void test_refused(void) {
    /* Each of these leaves the clip on the card as it was. */
    static const struct { char cmd; uint32_t length; int at; uint8_t xor, want; const char *what; } bad[] = {
        { 'U', DP_CLIP_MAX + 1, 0, 0, DPN_TOO_BIG, "too big" },
        { 'U', 0, 0, 0, DPN_BAD_REQUEST, "an empty clip" },
        { 'S', 5, 0, 0, DPN_BAD_REQUEST, "status with data" },
        { 'X', 5, 0, 0, DPN_BAD_REQUEST, "an unknown command" },
        { 'U', 100, 0, 1, DPN_BAD_REQUEST, "wrong magic" },
        { 'U', 100, 4, 3, DPN_BAD_REQUEST, "another version" },
        { 'U', 100, 7, 1, DPN_BAD_REQUEST, "a spare byte that isn't 0" },
        { 'U', 100, 15, 1, DPN_BAD_REQUEST, "a spare word that isn't 0" },
    };
    good_clip();
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        uint8_t head[DPN_HEADER];
        request(head, bad[i].cmd, bad[i].length);
        head[bad[i].at] ^= bad[i].xor;
        dpn_open();
        CHECK(dpn_wants_data(), "waits for the header");
        CHECK(send_bytes(head, DPN_HEADER, 5) || answer(), "answered: %s", bad[i].what);
        CHECK(reply[5] == bad[i].want && reply[6] == DP_UP_OK, "%s: result %u", bad[i].what, reply[5]);
        CHECK(dpn_data(clip, 500) == 500, "what follows is thrown away");
        dpn_close();
        turn();
        CHECK(rd(0xA) == DP_UP_OK && rd(3) == 10, "%s: the clip is still there", bad[i].what);
    }
    uint8_t head[DPN_HEADER];
    request(head, 'S', 0);
    dpn_open();
    CHECK((send_bytes(head, DPN_HEADER, 16) || answer()) && reply[5] == DPN_OK && reply[6] == DP_UP_OK &&
          get32(reply + 8) == 3016 && get32(reply + 12) == 10, "status: the clip's");
    dpn_close();
}

static void test_computer_goes_away(void) {
    uint8_t head[DPN_HEADER];
    uint32_t n = make_clip(20000, 3);
    good_clip();
    make_clip(20000, 3);

    /* in the header, and before Core 1 is asked: nothing has changed */
    request(head, 'U', n);
    dpn_open(); dpn_data(head, 10); dpn_close(); turn(); turn();
    CHECK(rd(0xA) == DP_UP_OK, "gone in the header: the clip is still there");
    dpn_open(); dpn_data(head, 16); dpn_close(); turn(); turn();
    CHECK(rd(0xA) == DP_UP_OK, "gone before the upload began: the same");

    /* while Core 1 is still to do the begin */
    core1_runs = false;
    dpn_open(); dpn_data(head, 16); turn(); dpn_close(); turn();
    core1_runs = true;
    for (int i = 0; i < 12; i++) turn();                    /* the begin's pieces, then the abort */
    CHECK(rd(0xA) == DP_UP_BAD, "gone as it began: BAD, not left receiving (state %u)", rd(0xA));

    /* in the data, then another computer at once */
    dpn_open(); send_bytes(head, 16, 16); send_bytes(clip, 5000, 1460);
    CHECK(rd(0xA) == DP_UP_NET && dpn_wants_data(), "receiving");
    dpn_close();
    CHECK(upload(n, 1460) && reply[5] == DPN_OK, "the next computer's upload is good");
    dpn_close();
    turn();
    CHECK(rd(0xA) == DP_UP_OK, "and stays");
}

static void test_6502_takes_over(void) {
    uint8_t head[DPN_HEADER];
    uint32_t n = make_clip(20000, 4);
    request(head, 'U', n);
    dpn_open(); send_bytes(head, 16, 16); send_bytes(clip, 5000, 1460);
    wr(9, 1);                                               /* the 6502 begins its own */
    CHECK(rd(0xA) == DP_UP_RECEIVING, "the 6502's upload wins");
    static uint8_t mine[3016];
    make_clip(3000, 8);
    memcpy(mine, clip, 3016);
    bool told = false;
    for (int i = 0; i < 3016; i++) {
        if (i == 100) told = dpn_data(clip, 1460) == 1460 && answer();
        wr(8, mine[i]);
        turn();
    }
    CHECK(told && reply[5] == DPN_TAKEN_OVER, "the computer is told");
    dpn_close();
    turn();
    wr(9, 2);
    for (int i = 0; i < 100; i++) turn();
    CHECK(rd(0xA) == DP_UP_OK && !memcmp(dp_clipbuf, mine, 3016), "and the 6502's clip is whole (state %u)", rd(0xA));

    /* the other way: a computer's upload replaces one the 6502 left unfinished */
    wr(9, 1); wr(8, 'A');
    good_clip();
}

/* The 6502 begins its own upload any number of turns after the computer's last byte */
static void test_taken_over_at_the_end(void) {
    uint8_t head[DPN_HEADER];
    for (int live_stream = 0; live_stream < 2; live_stream++) {
        int taken = 0, finished = 0;
        for (int late = 0; late < 40; late++) {
            uint32_t n = live_stream ? 5001 : make_clip(5000, 3);
            bool answered = false;
            request(head, live_stream ? 'L' : 'U', n);
            dpn_open(); send_bytes(head, 16, 16); send_bytes(clip, n - 1, 1460);
            CHECK(dpn_data(clip + n - 1, 1) == 1, "the last byte is taken");
            for (int i = 0; i < late && !answered; i++) answered = turn();
            uint32_t before = rd(0xA);
            wr(9, 1);
            answered = answered || answer();
            CHECK(answered && rd(0xA) == DP_UP_RECEIVING && !dp_live, "%d turns after the end: answered, and the 6502 has it", late);
            if (reply[5] == DPN_TAKEN_OVER) taken++;
            else {
                finished++;
                CHECK(reply[5] == DPN_OK && before == (live_stream ? DP_UP_LIVE_END : DP_UP_OK),
                      "%d turns: result %u only if it was complete (state %u)", late, reply[5], before);
            }
            dpn_close(); turn();
        }
        CHECK(taken > 3 && finished > 3, "both ways round (%d taken over, %d finished)", taken, finished);
    }
    good_clip();
}

static uint8_t live_byte(uint32_t i) { return (uint8_t)(i * 13 + (i >> 8) * 5 + (i >> 16)); }

/* A live stream of 'length' bytes; the 6502 reads at most 'pages' a turn, after looking at $C0n7. */
static void live(uint32_t length, uint32_t piece, uint32_t pages, uint32_t late) {
    uint8_t head[DPN_HEADER], buf[4096];
    uint32_t sent = 0, seen = 0, wrong = 0, most = 0;
    bool answered = false;
    request(head, 'L', length);
    dpn_open();
    send_bytes(head, 16, 16);
    for (uint32_t k = 0; k < 2000000 && !(answered && rd(0xA) == DP_UP_LIVE_END && rd(7) == 0); k++) {
        if (sent < length) {
            uint32_t want = length - sent < piece ? length - sent : piece;
            for (uint32_t i = 0; i < want; i++) buf[i] = live_byte(sent + i);
            sent += dpn_data(buf, want);
        }
        answered |= turn();
        if (k < late) continue;
        uint32_t ready = rd(7);
        if (ready > most) most = ready;
        if (ready > pages) ready = pages;
        for (uint32_t i = 0; i < ready * 256; i++, seen++) {
            wrong += rd(0xE) != (seen < length ? live_byte(seen) : 0);
        }
        if (k % 64 == 0) { wr(0xF, 0); wr(8, 0x55); wr(9, 2); }     /* none of these may disturb it */
    }
    CHECK(answered && reply[5] == DPN_OK && get32(reply + 8) == length, "live %u: answered OK", length);
    CHECK(seen == ((length + 255) & ~255u) && wrong == 0, "live %u: %u bytes read, %u wrong", length, seen, wrong);
    if (late && length > DP_LIVE_RING) CHECK(most == 255, "the buffer filled up (%u pages)", most);
    dpn_close();
    turn();
}

static void test_live(void) {
    live(1, 1460, 4, 0);
    live(256, 1460, 4, 0);
    live(100001, 1460, 1, 0);
    live(3 * DP_LIVE_RING + 77, 1460, 8, 0);            /* the 6502 keeps up */
    live(3 * DP_LIVE_RING + 77, 4096, 3, 1000);         /* it doesn't: the computer has to wait */
    live(2 * DP_LIVE_RING, 999, 255, 1000);

    /* the last byte fits, but the zeros after it don't until the 6502 reads on */
    uint8_t head[DPN_HEADER];
    static uint8_t full[DP_LIVE_RING - 255];
    uint32_t bad = 0;
    for (uint32_t i = 0; i < sizeof full; i++) full[i] = live_byte(i);
    request(head, 'L', sizeof full);
    dpn_open(); send_bytes(head, 16, 16); send_bytes(full, 256, 256);
    bad += rd(0xE) != full[0];
    send_bytes(full + 256, sizeof full - 256, 1460);
    CHECK(!answer() && rd(0xA) == DP_UP_LIVE, "no room for the last page's zeros: not ended yet");
    for (uint32_t i = 1; i < 256; i++) bad += rd(0xE) != full[i];
    CHECK(answer() && reply[5] == DPN_OK && rd(0xA) == DP_UP_LIVE_END, "room again: it ends");
    for (uint32_t i = 256; i < DP_LIVE_RING; i++) bad += rd(0xE) != (i < sizeof full ? full[i] : 0);
    CHECK(bad == 0 && rd(7) == 0, "all of it is right, with zeros at the end (%u wrong)", bad);
    dpn_close(); turn();

    request(head, 'L', 100000);
    dpn_open(); send_bytes(head, 16, 16); send_bytes(clip, 5000, 1460);
    CHECK(rd(0xA) == DP_UP_LIVE && rd(7) == 19, "19 whole pages of 5,000 bytes (%u)", rd(7));
    dpn_close(); turn(); turn();
    CHECK(rd(0xA) == DP_UP_BAD && rd(7) == 19, "the computer goes: state BAD, and what came in stays (%u pages)", rd(7));
    uint32_t off = 0;
    for (uint32_t i = 0; i < 19 * 256; i++) off += rd(0xE) != clip[i];
    CHECK(off == 0 && rd(7) == 0 && rd(0xA) == DP_UP_BAD, "the 6502 can still read those, then no more (%u wrong)", off);
    good_clip();
}

/* An endless stream (length 0): 'total' bytes, then the computer closes its sending side */
static void endless(uint32_t total, uint32_t piece, uint32_t pages, uint32_t late) {
    uint8_t head[DPN_HEADER], buf[4096];
    uint32_t sent = 0, seen = 0, wrong = 0, early = 0;
    bool answered = false, kept = true;
    request(head, 'L', 0);
    dpn_open();
    send_bytes(head, 16, 16);
    for (uint32_t k = 0; k < 2000000 && !(answered && rd(7) == 0); k++) {
        uint32_t want = total - sent < piece ? total - sent : piece;
        for (uint32_t i = 0; i < want; i++) buf[i] = live_byte(sent + i);
        if (want) sent += dpn_data(buf, want);
        else if (!answered && k > late / 2) kept &= dpn_end(true);
        answered |= turn();
        early += answered && sent < total;
        CHECK(!dpn_wants_data(), "no time-out while a live stream pauses");
        if (k < late) continue;
        uint32_t ready = rd(7);
        for (uint32_t i = 0; i < (ready > pages ? pages : ready) * 256; i++, seen++) {
            wrong += rd(0xE) != (seen < total ? live_byte(seen) : 0);
        }
    }
    CHECK(answered && !early && kept && reply[5] == DPN_OK && reply[6] == DP_UP_LIVE_END && get32(reply + 8) == total,
          "endless %u: answered OK at its end (%u bytes)", total, get32(reply + 8));
    CHECK(seen == ((total + 255) & ~255u) && wrong == 0, "endless %u: %u bytes read, %u wrong", total, seen, wrong);
    CHECK(!dpn_end(true), "answered: the connection can be closed");
    dpn_close(); turn();
}

static void test_endless(void) {
    uint8_t head[DPN_HEADER];
    endless(1, 1460, 4, 0);
    endless(256, 1460, 4, 0);
    endless(100001, 1460, 1, 0);
    endless(3 * DP_LIVE_RING + 77, 1460, 8, 0);
    endless(3 * DP_LIVE_RING + 77, 4096, 3, 1000);

    /* the end can come before Core 1 has begun it, or with data still to be taken */
    good_clip();
    request(head, 'L', 0);
    core1_runs = false;
    dpn_open(); dpn_data(head, 16);
    CHECK(dpn_end(false) && dpn_data(clip, 500) == 0 && dpn_end(false), "not begun yet: the connection is kept");
    core1_runs = true;
    for (int i = 0; i < 12; i++) turn();
    CHECK(dpn_end(false) && dpn_data(clip, 500) == 500 && !answer(), "begun: the data is taken, and not ended before it is told");
    CHECK(dpn_end(true) && answer() && reply[5] == DPN_OK && get32(reply + 8) == 500 && rd(7) == 2, "then it ends");
    dpn_close(); turn();

    dpn_open(); send_bytes(head, 16, 16);
    bool done = false;
    for (int i = 0; i < 100 && !done; i++) { CHECK(dpn_end(true), "kept until it is answered"); done = turn(); }
    CHECK(done && reply[5] == DPN_OK && get32(reply + 8) == 0 && rd(0xA) == DP_UP_LIVE_END &&
          rd(7) == 0, "an endless stream with nothing in it");
    dpn_close(); turn();

    /* broken off, or taken over by the 6502 */
    dpn_open(); send_bytes(head, 16, 16); send_bytes(clip, 5000, 1460);
    dpn_close(); turn(); turn();
    CHECK(rd(0xA) == DP_UP_BAD && rd(7) == 19, "the connection is lost: broken off, not ended");
    dpn_open(); send_bytes(head, 16, 16); send_bytes(clip, 5000, 1460);
    wr(9, 1);
    CHECK(dpn_end(true) && answer() && reply[5] == DPN_TAKEN_OVER, "the 6502 takes over at the end: told");
    dpn_close(); turn();

    /* a stream of known length takes no more than that */
    request(head, 'L', 300);
    dpn_open(); send_bytes(head, 16, 16);
    for (int i = 0; i < 12; i++) turn();                    /* (begun) */
    CHECK(dpn_data(clip, 500) == 300 && answer() && reply[5] == DPN_OK && get32(reply + 8) == 300 && rd(7) == 2,
          "500 bytes for a stream of 300: the first 300");
    dpn_close(); turn();

    /* closing means what it did for everything else */
    good_clip();
    dpn_open(); CHECK(!dpn_end(true), "closed before the header");
    dpn_data(head, 9); CHECK(!dpn_end(true), "closed in the header"); dpn_close(); turn();
    request(head, 'L', 5000);
    dpn_open(); send_bytes(head, 16, 16); send_bytes(clip, 300, 300);
    CHECK(!dpn_end(false) && !dpn_end(true), "closed in a stream of known length"); dpn_close(); turn(); turn();
    CHECK(rd(0xA) == DP_UP_BAD, "which is broken off");
    good_clip();
    request(head, 'S', 0);
    dpn_open(); dpn_data(head, 16); CHECK(!dpn_end(true), "closed after a status request"); dpn_close(); turn();
    CHECK(rd(0xA) == DP_UP_OK, "the clip is still there");
}

/* Core 1 begins and commits in pieces, and the 6502 can get in between any two of them */
static void test_between_pieces(void) {
    uint8_t head[DPN_HEADER];
    for (int live_stream = 0; live_stream < 2; live_stream++) {
        for (int pieces = 1; pieces < 9; pieces++) {
            good_clip();
            request(head, live_stream ? 'L' : 'U', 20000);
            core1_runs = false;
            dpn_open(); dpn_data(head, 16); turn();         /* asked */
            for (int i = 0; i < pieces; i++) dp_net_step();
            uint32_t state = rd(0xA);
            CHECK(state == (live_stream && dp_net_req == DP_REQ_NONE ? DP_UP_LIVE : DP_UP_NET),
                  "after %d pieces: state %u", pieces, state);
            wr(9, 1);                                       /* the 6502 begins its own */
            core1_runs = true;
            for (int i = 0; i < 12; i++) turn();
            CHECK(rd(0xA) == DP_UP_RECEIVING && !dp_live && dp_up_len == 0 && dp_net_req == DP_REQ_NONE,
                  "after %d pieces the 6502's upload wins (state %u)", pieces, rd(0xA));
            dpn_data(clip, 1460);
            CHECK(answer() && reply[5] == DPN_TAKEN_OVER, "and the computer is told");
            dpn_close(); turn();
        }
    }
    /* a stream after a stream: $C0n7 gives 0 until the new one has something */
    request(head, 'L', 50000);
    dpn_open(); send_bytes(head, 16, 16); send_bytes(clip, 50000, 1460);
    while (!turn()) { while (rd(7)) for (int i = 0; i < 256; i++) rd(0xE); }
    dpn_close(); turn();
    CHECK(rd(0xA) == DP_UP_LIVE_END && rd(7) == 0, "the first stream is read to its end");
    dpn_open(); dpn_data(head, 16);
    uint32_t phantom = 0;
    core1_runs = false;
    while (dp_net_req != DP_REQ_NONE || rd(0xA) != DP_UP_LIVE) {
        turn(); phantom += rd(7);
        dp_net_step(); phantom += rd(7);
    }
    core1_runs = true;
    CHECK(phantom == 0, "no pages that aren't there as the next one begins (%u)", phantom);
    dpn_close(); turn(); turn();
    good_clip();
}

/* What the Apple II sees of a command: begin, send, run; Core 0's turn is dp_cmd_take() */
static const char *line;
static void begin(void) { wr(0xD, DP_CMD_BEGIN); CHECK(rd(8) == DP_CMD_BUSY, "busy until Core 0 has looked"); CHECK(!dp_cmd_take(&line), "nothing to run yet"); }
static void type(const char *s) { while (*s) wr(0xC, *s++); }
static bool wiped(void) { for (int i = 0; i <= DP_CMD_MAX; i++) if (dp_cmd_line[i]) return false; return dp_cmd_len == 0; }

static void test_commands(void) {
    CHECK(rd(8) == DP_CMD_IDLE && rd(9) == 0 && !dp_cmd_take(&line), "idle at first");
    type("wifi status");
    CHECK(wiped(), "characters before a begin are ignored");
    wr(0xD, DP_CMD_RUN);
    CHECK(dp_cmd_take(&line) && !line, "nothing to run");
    dp_cmd_finish(DP_CMD_REFUSED, "no");
    CHECK(rd(8) == DP_CMD_REFUSED && rd(9) == 'n' && rd(9) == 'o' && rd(9) == 0 && rd(9) == 0, "refused, with its reason");
    begin();
    CHECK(rd(8) == DP_CMD_TYPING && rd(9) == 0, "the old answer is gone");
    type("hello");
    CHECK(rd(9) == 0 && rd(8) == DP_CMD_TYPING, "what was sent can't be read back");
    wr(0xD, DP_CMD_RUN);
    type("x");
    CHECK(rd(8) == DP_CMD_BUSY && rd(9) == 0, "busy");
    CHECK(dp_cmd_take(&line) && line && !strcmp(line, "hello"), "the command arrives");
    type("y");
    CHECK(!strcmp(line, "hello") && !dp_cmd_take(&line), "... once, and isn't changed while it runs");
    dp_cmd_finish(DP_CMD_OK, "world");
    CHECK(wiped() && rd(8) == DP_CMD_OK, "done, and wiped");
    dp_cmd_finish(DP_CMD_REFUSED, "late");
    CHECK(rd(8) == DP_CMD_OK && rd(9) == 'w', "one answer for a command");
    type("z");
    CHECK(wiped(), "characters after the answer are ignored");

    for (int how = 0; how < 4; how++) {                        /* cancelled by the program (3, 0), a new begin or Ctrl-Reset */
        begin();
        type("secret");
        if (how == 3) dp_cmd_cancel();
        else wr(0xD, how == 0 ? DP_CMD_CANCEL : how == 1 ? 0 : DP_CMD_BEGIN);
        CHECK(!dp_cmd_take(&line) && wiped() && rd(8) == (how == 2 ? DP_CMD_TYPING : DP_CMD_IDLE), "cancelled and wiped (%d)", how);
    }
    begin();                                                   /* cancelled while it runs: its answer is for nobody */
    type("scan");
    wr(0xD, DP_CMD_RUN);
    CHECK(dp_cmd_take(&line) && line, "runs");
    wr(0xD, DP_CMD_CANCEL);
    dp_cmd_finish(DP_CMD_OK, "late");
    CHECK(rd(8) == DP_CMD_BUSY && rd(9) == 0, "the answer comes too late");
    CHECK(!dp_cmd_take(&line) && rd(8) == DP_CMD_IDLE && rd(9) == 0, "idle again");
    begin();                                                   /* run and cancel between two of Core 0's looks */
    type("wifi forget");
    wr(0xD, DP_CMD_RUN); wr(0xD, DP_CMD_CANCEL);
    CHECK(!dp_cmd_take(&line) && wiped(), "cancelled before it ran");
    wr(0xD, DP_CMD_BEGIN); wr(0xD, DP_CMD_RUN);
    CHECK(dp_cmd_take(&line) && !line, "run without waiting for the begin");
    dp_cmd_finish(DP_CMD_REFUSED, "");

    for (int n = DP_CMD_MAX - 1; n <= DP_CMD_MAX + 300; n += n > DP_CMD_MAX ? 299 : 1) {
        begin();
        for (int i = 0; i < n; i++) wr(0xC, 'a');
        wr(0xD, DP_CMD_RUN);
        CHECK(dp_cmd_take(&line) && (n <= DP_CMD_MAX ? line && strlen(line) == (size_t)n : !line), "%d characters", n);
        dp_cmd_finish(DP_CMD_OK, "");
    }
    static char big[2000];
    memset(big, 'b', sizeof big - 1);
    begin(); type("q"); wr(0xD, DP_CMD_RUN); dp_cmd_take(&line);
    dp_cmd_finish(DP_CMD_OK, big);
    int got = 0;
    while (rd(9) == 'b') got++;
    CHECK(got == DP_CMD_ANSWER - 1 && rd(9) == 0, "a long answer is cut, and ends (%d)", got);
    srand(7);                                                  /* stray writes never make a command */
    int ran = 0;
    for (int i = 0; i < 200000; i++) {
        wr(0xC + rand() % 2, rand());
        if (rand() % 3 == 0 && dp_cmd_take(&line)) { ran += line && !strncmp(line, "wifi", 4); dp_cmd_finish(DP_CMD_OK, ""); }
    }
    CHECK(ran == 0, "stray writes");
    wr(0xD, DP_CMD_CANCEL); dp_cmd_take(&line);
}

/* Keys, joystick and progress going back to the computer */
static uint8_t ev[DPN_EVENT];
static bool event(void) { bool is = dpn_event(ev); if (is) dpn_event_sent(); return is; }
static void begin_input(uint32_t length, uint32_t every) {
    uint8_t head[DPN_HEADER];
    request(head, 'L', length);
    head[6] = DPN_INPUT;
    le32(head + 12, every);
    dpn_open();
    CHECK(!dpn_event(ev), "nothing before the header");
    send_bytes(head, 16, 16);
    for (int i = 0; i < 20; i++) turn();
}

static void test_input(void) {
    uint8_t head[DPN_HEADER];
    for (int i = 0; i < 40; i++) wr(4, 'x');                       /* typed before: for nobody */
    begin_input(0, 1024);
    CHECK(event() && !memcmp(ev, "A2IN\1", 5) && ev[5] == 0 && ev[8] == 0 && ev[9] == 0 && get32(ev + 16) == 0, "the first at once, and empty");
    CHECK(!event(), "then nothing");
    wr(4, 'A'); dp_devsel_write(4, 0x1FF);
    CHECK(dpn_event(ev) && dpn_event(ev) && ev[5] == 2, "offered until it is sent");
    wr(4, 'C');                                                   /* (between the offer and the sending) */
    dpn_event_sent();
    CHECK(ev[10] == 'A' && ev[11] == 0xFF, "the keys, in order");
    CHECK(event() && ev[5] == 1 && ev[10] == 'C' && !event(), "the third, once");
    for (int i = 0; i < 35; i++) wr(4, i);
    int got = 0, wrong = 0, n = 0, lost = 0;
    while (event()) { lost = ev[9]; for (int i = 0; i < ev[5]; i++) wrong += ev[10 + i] != got++; n++; }
    CHECK(got == DP_INPUT_KEYS && !wrong && n == 6 && lost == 3, "32 wait, 3 are lost and counted (%d, %d, %d)", got, n, lost);
    wr(5, 10); wr(6, 200);
    CHECK(!event(), "the joystick goes with its buttons");
    wr(7, 0xFD);
    CHECK(event() && ev[6] == 10 && ev[7] == 200 && ev[8] == 0x85, "the joystick");
    wr(7, 5);
    CHECK(!event(), "not again while it stays");
    wr(5, 11); wr(7, 5); wr(5, 12); wr(7, 4);
    CHECK(event() && ev[6] == 12 && ev[8] == 0x84 && !event(), "only the newest");
    dp_input_reset();
    CHECK(event() && ev[8] == 0 && ev[6] == 0, "gone after Ctrl-Reset");

    wr(7, 1);                                                     /* an old one: see the next stream */
    uint32_t sent = 0, seen = 0, told_at = 0, most = 0, bad = 0;  /* progress, round the ring and past its end */
    uint8_t buf[1000];
    while (sent < 3 * DP_LIVE_RING + 500) {
        sent += dpn_data(buf, sizeof buf);
        turn();
        for (uint32_t p = rd(7); p && seen + 256 <= sent; p--) {
            for (int i = 0; i < 256; i++) rd(0xE);
            seen += 256;
            if (event()) { bad += get32(ev + 16) != seen || ev[5]; told_at = seen; }
            if (seen - told_at > most) most = seen - told_at;
        }
    }
    CHECK(bad == 0 && most < 1024 && told_at > 3 * DP_LIVE_RING - 2000, "how far the 6502 is (%u wrong, %u late)", bad, most);
    wr(4, 'z');
    CHECK(dpn_end(true) && answer() && reply[5] == DPN_OK && get32(reply + 8) == sent, "the answer at the end");
    CHECK(!event(), "and nothing after it");
    dpn_close(); turn();

    begin_input(50000, 0);                                         /* of a given length; no progress wanted */
    CHECK(event() && ev[5] == 0 && ev[8] == 0, "the old key and joystick are gone");
    wr(7, 1);
    CHECK(event() && ev[8] == 0x81, "the same one given again is a new one");
    send_bytes(clip, 9000, 1460);
    for (int i = 0; i < 8192; i++) rd(0xE);
    CHECK(!event(), "progress only if it is wanted");
    wr(4, 'k');
    CHECK(event() && ev[5] == 1 && get32(ev + 16) == 8192, "but it comes along");
    wr(9, 1);                                                     /* the 6502 begins an upload */
    wr(4, 'l');
    CHECK(!event(), "not once the 6502 has taken over");
    CHECK(answer() && reply[5] == DPN_TAKEN_OVER, "the computer hears of it without sending more");
    dpn_close(); turn(); turn();

    begin_input(0, 1024);                                          /* all read: said, whatever the count */
    event();
    send_bytes(clip, 1536, 1536);
    for (int i = 0; i < 300; i++) rd(0xE);
    CHECK(!event(), "300 bytes are too few to tell");
    wr(4, 'k');
    CHECK(event() && get32(ev + 16) == 300, "along with a key");
    for (int i = 0; i < 1000; i++) rd(0xE);
    CHECK(!event(), "1,000 more, too");
    for (int i = 0; i < 236; i++) rd(0xE);
    CHECK(event() && get32(ev + 16) == 1536 && !event(), "all read: told, once");
    dpn_close(); turn(); turn();

    live(5000, 1460, 4, 0);                                       /* a stream without the flag */
    wr(4, 'q');
    CHECK(!event(), "never unasked");
    static const struct { char cmd; uint8_t flags, seven; uint32_t last; } no[] = { { 'U', 1, 0, 0 }, { 'S', 1, 0, 0 }, { 'L', 2, 0, 0 },
        { 'L', 3, 0, 0 }, { 'L', 1, 1, 0 }, { 'L', 0, 0, 1024 }, { 'U', 1, 0, 1024 } };
    for (unsigned i = 0; i < sizeof no / sizeof *no; i++) {
        request(head, no[i].cmd, no[i].cmd == 'S' ? 0 : 1000);
        head[6] = no[i].flags; head[7] = no[i].seven; le32(head + 12, no[i].last);
        dpn_open(); send_bytes(head, 16, 16);
        CHECK((reply[5] == DPN_BAD_REQUEST || answer()) && reply[5] == DPN_BAD_REQUEST && !event(), "refused (%u)", i);
        memset(reply, 0, sizeof reply);
        dpn_close(); turn();
    }
    good_clip();
}

int main(void) {
    test_commands();
    CHECK(dp_info.features == (DP_FEATURE_WIFI | DP_FEATURE_COMMANDS | DP_FEATURE_INPUT) && !dp_info.update[0] && !dp_info.update[1], "$Cn15: Wi-Fi, no updates");
    test_between_pieces();
    test_upload();
    test_refused();
    test_computer_goes_away();
    test_6502_takes_over();
    test_taken_over_at_the_end();
    test_live();
    test_endless();
    test_input();
    printf("data port network host tests: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
