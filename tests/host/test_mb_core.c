/*
 * Host unit tests for mb_core: the 6522 VIA model and the AY register protocol as the Apple II
 * drives them through mb_core_bus_read() / mb_core_bus_write(), with the PHI0 cycle count (mb_cycles())
 * advanced one cycle at a time, and Core 1's steps between bus accesses.
 *
 * Build and run: make -C tests/host
 *
 * CHECK() failures fail the run. KNOWN() reports a documented difference from the 6522
 * datasheet without failing, so the list stays visible.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>

#include "mb_core.h"
#include "stubs.h"

static int checks, failures, known;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; \
    printf("  FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define KNOWN(cond, ...) do { if (!(cond)) { known++; \
    printf("  KNOWN DIFFERENCE %s: ", __func__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the Apple II side: offsets within $Cn00-$CnFF ---- */
enum { ORB = 0, ORA = 1, DDRB = 2, DDRA = 3, T1CL = 4, T1CH = 5, T1LL = 6, T1LH = 7,
       T2CL = 8, T2CH = 9, SR = 10, ACR = 11, PCR = 12, IFR = 13, IER = 14, ORA_NH = 15 };
#define LEFT 0x00
#define RIGHT 0x80

static uint8_t rd(int via, int reg) {
    uint8_t v = mb_core_bus_read(via | reg);
    mb_core_bus_read_post(via | reg);
    return v;
}
static void wr(int via, int reg, uint8_t v) { mb_core_bus_write(via | reg, v, mb_host_cycles); }
/* One PHI0 cycle, then everything Core 1 would do between bus accesses. True if the IRQ line changed. */
static bool tick(void) { mb_host_cycles++; return mb_core_tick_all(mb_host_cycles) >= 0; }
static void ticks(int n) { while (n--) tick(); }

/* AY access the way Mockingboard software does it: ORB control codes 7 latch, 6 write, 5 read,
 * 4 inactive, 0 reset; register number and data through ORA. */
static void ay_write(int via, int reg, uint8_t val) {
    wr(via, DDRA, 0xFF); wr(via, DDRB, 0xFF);
    wr(via, ORA, reg); wr(via, ORB, 7); wr(via, ORB, 4);
    wr(via, ORA, val); wr(via, ORB, 6); wr(via, ORB, 4);
}
static uint8_t ay_read(int via, int reg) {
    wr(via, DDRA, 0xFF);
    wr(via, ORA, reg); wr(via, ORB, 7); wr(via, ORB, 4);
    wr(via, DDRA, 0x00); wr(via, ORB, 5);
    uint8_t v = rd(via, ORA);
    wr(via, ORB, 4); wr(via, DDRA, 0xFF);
    return v;
}

static void fresh(void) { mb_core_init(); }

/* ---- VIA registers ---- */
static void test_reset_state(void) {
    fresh();
    for (int via = 0; via <= 0x80; via += 0x80) {
        CHECK(rd(via, DDRA) == 0x00 && rd(via, DDRB) == 0x00, "DDRs 0 after reset");
        CHECK(rd(via, IER) == 0x80, "IER reads $80 with nothing enabled (got %02X)", rd(via, IER));
        CHECK((rd(via, IFR) & 0x7F) == 0, "IFR clear after reset");
        CHECK(rd(via, ORA) == 0xFF, "port A reads $FF as inputs (AY inactive)");
        CHECK(rd(via, T1LL) == 0xFF && rd(via, T1LH) == 0xFF, "T1 latch $FFFF after reset");
    }
    CHECK(!mb_core_get_irq(), "no IRQ after reset");
}

static void test_ports_and_ddr(void) {
    fresh();
    wr(LEFT, DDRA, 0xF0); wr(LEFT, ORA, 0x5A);
    CHECK(rd(LEFT, ORA) == ((0x5A & 0xF0) | 0x0F), "ORA read mixes outputs and inputs (got %02X)", rd(LEFT, ORA));
    CHECK(rd(LEFT, ORA_NH) == rd(LEFT, ORA), "$F reads port A like $1");
    wr(LEFT, DDRB, 0xFF); wr(LEFT, ORB, 0x04);
    CHECK(rd(LEFT, ORB) == 0x04, "ORB read back");
    CHECK(rd(RIGHT, DDRA) == 0x00, "the right VIA is separate");
}

static void test_registers_read_back(void) {
    fresh();
    for (int v = 0; v < 256; v += 37) {
        wr(LEFT, T1LL, v); wr(LEFT, T1LH, v ^ 0xFF);
        CHECK(rd(LEFT, T1LL) == v && rd(LEFT, T1LH) == (v ^ 0xFF), "T1 latch read back %02X", v);
        wr(RIGHT, ACR, v & 0x1F); wr(RIGHT, PCR, v);
        CHECK(rd(RIGHT, ACR) == (v & 0x1F) && rd(RIGHT, PCR) == v, "ACR/PCR read back %02X", v);
        wr(LEFT, SR, v);
        CHECK(rd(LEFT, SR) == v, "SR read back %02X", v);
    }
}

static void test_ier_ifr(void) {
    fresh();
    wr(LEFT, IER, 0x80 | 0x40);
    CHECK(rd(LEFT, IER) == 0xC0, "IER bit 7 set sets bits (got %02X)", rd(LEFT, IER));
    wr(LEFT, IER, 0x40);
    CHECK(rd(LEFT, IER) == 0x80, "IER bit 7 clear clears bits");
    /* T1 one-shot with IER on: IFR6 then the IRQ line */
    wr(LEFT, IER, 0xC0);
    wr(LEFT, T1CL, 3); wr(LEFT, T1CH, 0);
    bool changed = false;
    for (int i = 0; i < 10; i++) changed |= tick();
    CHECK(rd(LEFT, IFR) == 0xC0, "IFR6 and bit 7 after T1 times out (got %02X)", rd(LEFT, IFR));
    CHECK(mb_core_get_irq() && changed, "IRQ line asserted, and the tick said it changed");
    wr(LEFT, IFR, 0x40);
    CHECK((rd(LEFT, IFR) & 0x40) == 0, "writing 1 to IFR6 clears it");
    mb_core_update_irq();
    CHECK(!mb_core_get_irq(), "IRQ released once the flag is clear");
}

static void test_t1_documented_count(void) {
    /* via6522.c: "after 15 Phi0 ticks, exactly 14 decrements have taken effect, yielding N - 14
     * ($F1 for N=$FF)" */
    fresh();
    wr(LEFT, T1CL, 0xFF); wr(LEFT, T1CH, 0x00);
    ticks(15);
    CHECK(rd(LEFT, T1CL) == 0xF1, "T1 = N - 14 after 15 ticks (got %02X)", rd(LEFT, T1CL));
    fresh();
    wr(LEFT, T2CL, 0xFF); wr(LEFT, T2CH, 0x00);
    ticks(15);
    CHECK(rd(LEFT, T2CL) == 0xF1, "T2 = N - 14 after 15 ticks (got %02X)", rd(LEFT, T2CL));
}

static int ticks_until_ifr(int via, uint8_t bit, int limit) {
    for (int i = 1; i <= limit; i++) {
        tick();
        if (mb_vias[via ? 1 : 0].ifr & bit) return i;
    }
    return -1;
}

static void test_t1_one_shot(void) {
    fresh();
    const int n = 100;
    wr(LEFT, T1CL, n); wr(LEFT, T1CH, 0);
    int t = ticks_until_ifr(LEFT, 0x40, 1000);
    CHECK(t > 0, "one-shot T1 sets IFR6");
    CHECK(t == n + 2, "T1 one-shot IFR6 after %d ticks; the datasheet says N + 1.5 cycles, so N + 2 = %d here", t, n + 2);
    rd(LEFT, T1CL);                                   /* reading T1C-L clears IFR6 */
    CHECK((rd(LEFT, IFR) & 0x40) == 0, "reading T1C-L clears IFR6");
    ticks(3 * (n + 2));
    CHECK((rd(LEFT, IFR) & 0x40) == 0, "one-shot: no second IFR6 without a new T1C-H write");
}

static void test_t1_free_run(void) {
    fresh();
    const int n = 50;
    wr(LEFT, ACR, 0x40);
    wr(LEFT, T1CL, n); wr(LEFT, T1CH, 0);
    int first = ticks_until_ifr(LEFT, 0x40, 1000);
    CHECK(first > 0, "free-run T1 sets IFR6");
    int periods[4];
    for (int k = 0; k < 4; k++) {
        wr(LEFT, IFR, 0x40);
        periods[k] = ticks_until_ifr(LEFT, 0x40, 1000);
    }
    CHECK(periods[0] > 0 && periods[0] == periods[1] && periods[1] == periods[2] && periods[2] == periods[3],
          "free-run period is steady (%d %d %d %d)", periods[0], periods[1], periods[2], periods[3]);
    CHECK(periods[0] == n + 2, "T1 free-run period is %d ticks; the 6522 datasheet gives N + 2 = %d", periods[0], n + 2);
}

static void test_t2_one_shot(void) {
    fresh();
    wr(RIGHT, T2CL, 20); wr(RIGHT, T2CH, 0);
    int t = ticks_until_ifr(RIGHT, 0x20, 1000);
    CHECK(t > 0, "T2 sets IFR5");
    rd(RIGHT, T2CL);
    CHECK((rd(RIGHT, IFR) & 0x20) == 0, "reading T2C-L clears IFR5");
    ticks(70000);                                     /* T2 rolls over at $FFFF: no second flag */
    CHECK((rd(RIGHT, IFR) & 0x20) == 0, "T2 one-shot: no second IFR5 on roll-over");

    /* with its interrupt on: IFR5 and bit 7, and the IRQ line until the flag is cleared */
    wr(RIGHT, IER, 0xA0);
    wr(RIGHT, T2CL, 3); wr(RIGHT, T2CH, 0);
    CHECK(!mb_core_get_irq(), "no IRQ before T2 times out");
    ticks(10);
    CHECK(rd(RIGHT, IFR) == 0xA0 && mb_core_get_irq(), "T2's IRQ (IFR %02X)", rd(RIGHT, IFR));
    rd(RIGHT, T2CL);
    ticks(1);
    CHECK((rd(RIGHT, IFR) & 0xA0) == 0 && !mb_core_get_irq(), "IRQ released once T2C-L is read");
}

static void test_full_range_timers(void) {
    /* A timer started from $FFFF counts the whole range: a 6522 times out after N + 2 = 65537 cycles,
     * not on the next one. */
    fresh();
    wr(LEFT, T2CL, 0xFF); wr(LEFT, T2CH, 0xFF);
    ticks(15);
    CHECK(rd(LEFT, T2CH) == 0xFF && (rd(LEFT, IFR) & 0x20) == 0,
          "T2 from $FFFF: still $FFxx and no IFR5 after 15 ticks (got %02X, IFR %02X)", rd(LEFT, T2CH), rd(LEFT, IFR));
    int t = 15 + ticks_until_ifr(LEFT, 0x20, 70000);
    CHECK(t > 65000, "T2 from $FFFF times out after the full range (IFR5 after %d ticks)", t);
    CHECK(t == 65537, "T2 from $FFFF times out after %d ticks; N + 2 = 65537", t);
    fresh();
    wr(LEFT, T1CL, 0xFF); wr(LEFT, T1CH, 0xFF);
    t = ticks_until_ifr(LEFT, 0x40, 70000);
    CHECK(t > 65000, "T1 one-shot from $FFFF times out after the full range (IFR6 after %d ticks)", t);
    CHECK(t == 65537, "T1 one-shot from $FFFF times out after %d ticks; N + 2 = 65537", t);
}

/* ---- the timers worked out from the cycle count ---- */
static uint16_t rd16(int via, int lo) {   /* both bytes in one cycle (the test can, a 6502 can't) */
    uint8_t h = rd(via, lo + 1);
    return (uint16_t)(rd(via, lo) | h << 8);
}

static void test_t1_sequence(void) {
    /* The 6522 sequence around a time-out: N ... 1, 0, $FFFF, then N again (free-run, period N + 2). */
    fresh();
    const int n = 5;
    wr(LEFT, ACR, 0x40);
    wr(LEFT, T1CL, n); wr(LEFT, T1CH, 0);
    static const uint16_t want[] = {5, 4, 3, 2, 1, 0, 0xFFFF, 5, 4, 3, 2, 1, 0, 0xFFFF, 5};
    for (unsigned k = 0; k < sizeof want / sizeof want[0]; k++) {
        mb_host_cycles++;                         /* read before Core 1's steps: the read catches up */
        uint16_t v = rd16(LEFT, T1CL);
        CHECK(v == want[k], "T1 %u cycles after the write: got %04X, want %04X", k + 1, v, want[k]);
        mb_core_tick_all(mb_host_cycles);
    }
}

static void test_t2_counts_on(void) {
    /* T2 reads N in the cycle after the write, times out at $FFFF and counts on down: $FFFE, ... */
    fresh();
    wr(LEFT, T2CL, 3); wr(LEFT, T2CH, 0);
    static const uint16_t want[] = {3, 2, 1, 0, 0xFFFF, 0xFFFE, 0xFFFD};
    for (unsigned k = 0; k < sizeof want / sizeof want[0]; k++) {
        mb_host_cycles++;
        bool before = mb_vias[0].ifr & 0x20;
        uint16_t v = rd16(LEFT, T2CL);            /* (the T2C-L read clears IFR5 again) */
        if (k == 4) CHECK(!before, "no IFR5 before the time-out cycle");
        CHECK(v == want[k], "T2 %u cycles after the write: got %04X, want %04X", k + 1, v, want[k]);
        mb_core_tick_all(mb_host_cycles);
    }
}

static void test_flags_in_the_time_out_cycle(void) {
    /* A read in the very cycle of a time-out sees it, before Core 1's idle loop gets there. */
    fresh();
    wr(LEFT, T1CL, 10); wr(LEFT, T1CH, 0);
    mb_host_cycles += 11;                         /* one cycle before: no flag */
    CHECK((rd(LEFT, IFR) & 0x40) == 0, "no IFR6 the cycle before the time-out");
    mb_host_cycles += 1;                          /* the time-out cycle, no steps run yet */
    CHECK((rd(LEFT, IFR) & 0x40) != 0, "IFR read in the time-out cycle sees IFR6");
    fresh();
    wr(LEFT, T2CL, 10); wr(LEFT, T2CH, 0);
    mb_host_cycles += 12;
    rd(LEFT, T2CL);                               /* clears IFR5: the time-out must not come after */
    mb_core_tick_all(mb_host_cycles + 5);
    CHECK((mb_vias[0].ifr & 0x20) == 0, "a T2C-L read in the time-out cycle clears IFR5 for good");
    fresh();
    wr(LEFT, T1CL, 10); wr(LEFT, T1CH, 0);
    mb_host_cycles += 12;
    mb_core_tick_all(mb_host_cycles);             /* as board.c does before a write */
    wr(LEFT, IFR, 0x40);
    mb_core_tick_all(mb_host_cycles + 5);
    CHECK((mb_vias[0].ifr & 0x40) == 0, "an IFR write in the time-out cycle clears IFR6 for good");
}

static void test_latch_change_next_period(void) {
    /* A new latch (T1L-L/H) is used from the next reload; the period running finishes as it was. */
    fresh();
    wr(LEFT, ACR, 0x40);
    wr(LEFT, T1CL, 20); wr(LEFT, T1CH, 0);
    ticks(5);
    wr(LEFT, T1LL, 40);
    wr(LEFT, IFR, 0x40);
    int first = 5 + ticks_until_ifr(LEFT, 0x40, 1000);
    CHECK(first == 22, "the running period keeps the old latch (IFR6 at %d, want 22)", first);
    wr(LEFT, IFR, 0x40);
    int next = ticks_until_ifr(LEFT, 0x40, 1000);
    CHECK(next == 42, "the next period uses the new latch (%d, want 42)", next);
}

static void test_one_shot_keeps_counting(void) {
    /* One-shot: after the time-out T1 reloads from the latch and counts on, with no new flag. */
    fresh();
    wr(LEFT, T1CL, 8); wr(LEFT, T1CH, 0);
    ticks(10);                                    /* the time-out */
    wr(LEFT, IFR, 0x40);
    ticks(1);
    CHECK(rd16(LEFT, T1CL) == 8, "reloaded to N after the one-shot time-out (got %04X)", rd16(LEFT, T1CL));
    ticks(50);
    CHECK((mb_vias[0].ifr & 0x40) == 0, "no second flag in one-shot mode");
    wr(LEFT, T1LH, 0);                            /* a T1L-H write doesn't re-arm it (6522, MAME) */
    CHECK(ticks_until_ifr(LEFT, 0x40, 100) < 0, "T1L-H write leaves a fired one-shot T1 quiet");
    wr(LEFT, T1CH, 0);                            /* a T1C-H write does */
    int t = ticks_until_ifr(LEFT, 0x40, 100);
    CHECK(t > 0 && t <= 10, "T1C-H write re-arms one-shot: IFR6 at the time-out (%d)", t);
}

static void test_catch_up_after_a_stall(void) {
    /* Core 1 busy for many periods: nothing is lost or drifts; the count stays exact. */
    fresh();
    wr(LEFT, ACR, 0x40);
    wr(LEFT, T1CL, 98); wr(LEFT, T1CH, 0);       /* period 100 */
    uint32_t w = mb_host_cycles;
    mb_host_cycles += 100 * 1000 + 37;            /* 1000 periods later, no steps run */
    uint16_t v = rd16(LEFT, T1CL);
    CHECK(v == 62, "T1 exact after 1000 periods unattended (got %d, want %d)", v, 62);
    CHECK((uint32_t)(mb_vias[0].t1_due - w) == 100 * 1001, "next time-out in step with the first");
}

static void test_count_wraps(void) {
    /* The cycle count wraps at 2^32 (about 71 minutes): timers carry on across it. */
    mb_host_cycles = 0xFFFFFF00u;
    fresh();
    wr(LEFT, ACR, 0x40);
    wr(LEFT, T1CL, 0xFE); wr(LEFT, T1CH, 0);     /* period 256: times out at 0 exactly */
    int t = ticks_until_ifr(LEFT, 0x40, 1000);
    CHECK(t == 256, "T1 times out across the wrap (%d)", t);
    wr(LEFT, IFR, 0x40);
    CHECK(ticks_until_ifr(LEFT, 0x40, 1000) == 256, "and keeps its period after it");
    mb_host_cycles = 0;
}

static void test_power_up_counters(void) {
    /* After reset both counters read $FFFF and count down; T1's free-running time-outs set no flag. */
    fresh();
    ticks(1);
    CHECK(rd16(LEFT, T1CL) == 0xFFFE && rd16(RIGHT, T2CL) == 0xFFFE, "counters count down from $FFFF");
    ticks(70000);
    CHECK((mb_vias[0].ifr & 0x60) == 0 && (mb_vias[1].ifr & 0x60) == 0, "no timer flag without a timer write");
}

/* ---- the AY protocol ---- */
static const uint8_t mask[14] = { 0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF, 0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F };

static void test_ay_write_read_all(void) {
    fresh();
    for (int via = 0; via <= 0x80; via += 0x80) {
        wr(via, DDRB, 0xFF); wr(via, ORB, 0); wr(via, ORB, 4);
        for (int pass = 0; pass < 8; pass++) {
            for (int r = 0; r < 14; r++) {
                uint8_t v = (uint8_t)(r * 29 + pass * 71 + via);
                ay_write(via, r, v);
                CHECK(ay_read(via, r) == (v & mask[r]), "%s AY reg %d: wrote %02X read %02X",
                      via ? "right" : "left", r, v, ay_read(via, r));
            }
        }
    }
}

static void test_ay_chips_independent(void) {
    fresh();
    ay_write(LEFT, 0, 0x11);
    ay_write(RIGHT, 0, 0x22);
    CHECK(ay_read(LEFT, 0) == 0x11 && ay_read(RIGHT, 0) == 0x22, "each VIA has its own AY");
}

static void test_ay_reset_and_inactive(void) {
    fresh();
    ay_write(LEFT, 8, 0x0F);
    wr(LEFT, ORB, 0); wr(LEFT, ORB, 4);
    CHECK(ay_read(LEFT, 8) == 0, "ORB code 0 resets the AY registers");
    wr(LEFT, DDRA, 0x00); wr(LEFT, ORB, 4);
    CHECK(rd(LEFT, ORA) == 0xFF, "inactive: port A floats high");
}

static void test_ay_writes_queued(void) {
    fresh();
    uint32_t h0 = mb_audio_queues[0].head;
    ay_write(LEFT, 7, 0x3E);
    CHECK(mb_audio_queues[0].head == h0 + 1, "an AY write goes into the left queue");
    CHECK(mb_audio_queues[1].head == 0, "and not the right one");
    for (int i = 0; i < 100000; i++) ay_write(LEFT, 0, i);      /* nothing drains it here */
    CHECK(mb_audio_queues[0].overflow_count > 0, "a full queue counts overflows instead of blocking");
    CHECK(ay_read(LEFT, 0) == (99999 & 0xFF), "registers still track writes when the queue is full");
}

/* ---- AY write timing (mb_core_produce_pcm's timeline) ---- */
#define BLOCK 64                                /* the USB backend's block */
#define BLOCK_US (BLOCK * 1000000.0 / 44100)

static void timed_start(void) {
    fresh();
    mb_host_time_us += 1000000;                 /* any earlier timeline is long idle */
    stub_applied_n = 0;
}

/* The 6502 writes channel A's volume every `period_us` (sample playback) while the backend renders.
 * The USB backend renders one BLOCK every BLOCK_US. The Bluetooth backend renders a whole packet at
 * once when it is due: `frames` SBC frames of `frame` samples back to back, at the same moment.
 * Returns the number of writes made. */
static int play_bursts(uint32_t t0, int n, double period_us, int packets, int frames, int frame) {
    static int16_t pcm[512 * 2];
    double packet_us = frames * frame * 1000000.0 / 44100;
    int k = 0;
    for (int b = 0; b < packets; b++) {
        uint32_t at = t0 + (uint32_t)(b * packet_us);
        while (k < n && t0 + (uint32_t)(k * period_us) < at) {
            mb_host_time_us = t0 + (uint32_t)(k * period_us);
            ay_write(LEFT, 8, k & 15);
            k++;
        }
        mb_host_time_us = at;
        mb_core_begin_render(frames * frame);
        for (int f = 0; f < frames; f++) {
            mb_core_produce_pcm(pcm, frame);
        }
    }
    return k;
}

static int play_samples(uint32_t t0, int n, double period_us, int blocks) {
    return play_bursts(t0, n, period_us, blocks, 1, BLOCK);
}

/* The writes made by play_*() from stub_applied[first] on: each applied once, in order, at its own
 * sample (5-6 apart, as written every 125.4 us), at a steady delay. */
static void check_samples_ex(int first, int n, const char *how, int steady) {
    int vol = 0, bad_order = 0, bad_gap = 0, clumped = 0;
    long prev = -1;
    double lag_min = 1e9, lag_max = -1e9;
    for (int i = first; i < stub_applied_n; i++) {
        stub_applied_t *a = &stub_applied[i];
        if (a->reg != 8) continue;
        if (a->value != (vol & 15)) bad_order++;
        if (a->sample < 0) continue;
        if (prev >= 0) {
            long gap = a->sample - prev;
            if (gap == 0) clumped++;
            else if (gap < 5 || gap > 6) bad_gap++;
        }
        double lag = a->sample - a->t_us * 0.0441;      /* rendered sample vs written time */
        if (vol > 20) { if (lag < lag_min) lag_min = lag; if (lag > lag_max) lag_max = lag; }
        prev = a->sample;
        vol++;
    }
    CHECK(vol == n, "%s: every write is applied, once (%d of %d)", how, vol, n);
    CHECK(bad_order == 0, "%s: in the order written (%d out of order)", how, bad_order);
    CHECK(clumped == 0 && bad_gap == 0,
          "%s: each at its own sample, 5-6 samples apart like the 6502 wrote them (%d share a sample, %d off)",
          how, clumped, bad_gap);
    if (steady) {
        CHECK(lag_max - lag_min <= 2.0, "%s: at a steady delay (spread %.2f samples)", how, lag_max - lag_min);
    }
}

static void check_samples(int first, int n, const char *how) {
    check_samples_ex(first, n, how, 1);
}

static void test_ay_writes_timed(void) {
    timed_start();
    uint32_t t0 = mb_host_time_us;
    /* latch register 8 and the mixer first, then 400 samples at 125.4 us (a2kit's 7,972 Hz) */
    ay_write(LEFT, 7, 0x3F);
    int first = stub_applied_n;
    int n = play_samples(t0 + 100, 400, 1e6 / 7972, 60);
    CHECK(n == 400, "USB blocks: all 400 writes made (%d)", n);
    check_samples(first, n, "USB blocks");
}

static void test_ay_writes_bursts(void) {
    /* Bluetooth: 5 and 7 SBC frames of 128 samples per packet (MTU 672 / 895 at bitpool 53). */
    static const int frames[] = {5, 7};
    for (int i = 0; i < 2; i++) {
        timed_start();
        uint32_t t0 = mb_host_time_us;
        ay_write(LEFT, 7, 0x3F);
        int first = stub_applied_n;
        int n = play_bursts(t0 + 100, 400, 1e6 / 7972, 12, frames[i], 128);
        char how[40];
        snprintf(how, sizeof how, "Bluetooth, %d frames a packet", frames[i]);
        CHECK(n == 400, "%s: all 400 writes made (%d)", how, n);
        check_samples(first, n, how);
    }
}

static void test_ay_writes_after_prefill(void) {
    /* A USB stream opens: the backend fills its ring buffer at once (~8 blocks back to back), then
     * renders a block every BLOCK_US. Writes from the very start must still each get their own
     * sample: the timeline may not be left ahead of real time by the burst. */
    timed_start();
    uint32_t t0 = mb_host_time_us;
    ay_write(LEFT, 7, 0x3F);
    static int16_t pcm[BLOCK * 2];
    for (int i = 0; i < 8; i++) mb_core_produce_pcm(pcm, BLOCK);
    int first = stub_applied_n;
    int n = play_samples(t0 + 100, 400, 1e6 / 7972, 60);
    CHECK(n == 400, "USB prefill: all 400 writes made (%d)", n);
    check_samples(first, n, "USB prefill");
}

static void test_ay_writes_late_packet(void) {
    /* Bluetooth: the timer fires 15 ms late for one packet, then renders the next straight after
     * (1 ms later) to catch up. No two writes may share a sample. (The late packet leaves the
     * timeline behind real time and the catch-up brings it back, so this held before the forward
     * snap too; it guards the snap's handling of both.) */
    timed_start();
    uint32_t t0 = mb_host_time_us;
    ay_write(LEFT, 7, 0x3F);
    int first = stub_applied_n;
    static int16_t pcm[512 * 2];
    const int frames = 7, frame = 128, packets = 12, n = 400;
    double packet_us = frames * frame * 1000000.0 / 44100, period_us = 1e6 / 7972;
    int k = 0;
    for (int b = 0; b < packets; b++) {
        double late = (b == 4) ? 15000 : (b == 5) ? 16000 - packet_us : 0;
        uint32_t at = t0 + (uint32_t)(b * packet_us + late);
        while (k < n && t0 + 100 + (uint32_t)(k * period_us) < at) {
            mb_host_time_us = t0 + 100 + (uint32_t)(k * period_us);
            ay_write(LEFT, 8, k & 15);
            k++;
        }
        mb_host_time_us = at;
        mb_core_begin_render(frames * frame);
        for (int f = 0; f < frames; f++) mb_core_produce_pcm(pcm, frame);
    }
    CHECK(k == n, "late packet: all %d writes made (%d)", n, k);
    check_samples_ex(first, k, "late packet", 0);
}

static void test_ay_writes_stalled_renderer(void) {
    /* Blocks stop coming but the stream is still open (Bluetooth RF stall, USB host not pulling):
     * a fast writer fills the queue. mb_core_task() drains it before it overflows: writes lose
     * their timing, never their effect. */
    timed_start();
    static int16_t pcm[BLOCK * 2];
    mb_core_produce_pcm(pcm, BLOCK);            /* a renderer is active */
    stub_applied_n = 0;
    uint32_t over0 = mb_audio_queues[0].overflow_count;
    int n = 3000;
    for (int i = 0; i < n; i++) {
        ay_write(LEFT, 8, i & 15);
        if (i % 50 == 49) mb_core_task();      /* the main loop keeps running */
    }
    int bad_order = 0;
    for (int i = 0; i < stub_applied_n; i++) {
        if (stub_applied[i].value != (i & 15)) bad_order++;
    }
    uint32_t left = mb_audio_queues[0].head - mb_audio_queues[0].tail;
    CHECK(mb_audio_queues[0].overflow_count == over0, "a stalled renderer drops no writes (%u dropped)",
          (unsigned)(mb_audio_queues[0].overflow_count - over0));
    CHECK(stub_applied_n + (int)left == n && bad_order == 0,
          "the oldest are applied at once, in order (%d applied, %u queued, %d out of order)",
          stub_applied_n, (unsigned)left, bad_order);
}

static void test_ay_writes_idle_wrap(void) {
    /* Long after the stream stopped, the 32-bit microsecond clock wraps round to the last block's
     * time: writes must still apply at once. */
    timed_start();
    static int16_t pcm[BLOCK * 2];
    mb_core_produce_pcm(pcm, BLOCK);
    mb_host_time_us += 200000;
    mb_core_task();                             /* the stream has stopped */
    mb_host_time_us += 0xFFFFFFFFu - 200000u + 50000u;   /* 2^32 us later, +50 ms */
    stub_applied_n = 0;
    ay_write(LEFT, 9, 0x07);
    mb_core_task();
    CHECK(stub_applied_n == 1 && stub_applied[0].sample == -1,
          "71.6 minutes after the stream stopped, writes still apply at once (%d applied)", stub_applied_n);
}

static void test_ay_writes_timeline_drift(void) {
    /* The audio clock runs 0.1% fast against the Pico timer (far more than real crystals): the
     * timeline still follows, with no jumps, and the delay stays bounded. */
    timed_start();
    uint32_t t0 = mb_host_time_us;
    static int16_t pcm[BLOCK * 2];
    double block_us = BLOCK_US / 1.001;
    int k = 0, n = 4000;
    for (int b = 0; b < 3000; b++) {
        uint32_t at = t0 + (uint32_t)(b * block_us);
        while (k < n && t0 + (uint32_t)(k * 125.4) < at) {
            mb_host_time_us = t0 + (uint32_t)(k * 125.4);
            ay_write(LEFT, 8, k & 15);
            k++;
        }
        mb_host_time_us = at;
        mb_core_produce_pcm(pcm, BLOCK);
    }
    int clumped = 0, applied = 0;
    long prev = -1;
    for (int i = 0; i < stub_applied_n; i++) {
        if (stub_applied[i].reg != 8 || stub_applied[i].sample < 0) continue;
        if (prev >= 0 && stub_applied[i].sample == prev) clumped++;
        prev = stub_applied[i].sample; applied++;
    }
    CHECK(applied == n, "all %d writes applied (%d)", n, applied);
    CHECK(clumped == 0, "none share a sample though the clocks differ (%d did)", clumped);
}

static void test_ay_writes_without_renderer(void) {
    /* No audio stream (USB closed, no speaker): writes still reach the synthesizer, at once,
     * so its state is right when a stream opens. */
    timed_start();
    ay_write(LEFT, 9, 0x0C);
    ay_write(RIGHT, 10, 0x0A);
    mb_core_task();
    CHECK(stub_applied_n == 2 && stub_applied[0].sample == -1 && stub_applied[1].chip == 1,
          "mb_core_task applies writes while nothing renders (%d applied)", stub_applied_n);

    /* While blocks are produced, mb_core_task leaves the writes to them ... */
    static int16_t pcm[BLOCK * 2];
    mb_core_produce_pcm(pcm, BLOCK);
    stub_applied_n = 0;
    ay_write(LEFT, 9, 0x05);
    mb_core_task();
    CHECK(stub_applied_n == 0, "and leaves them to the renderer while it runs");
    uint32_t t = mb_host_time_us;
    for (int b = 1; b <= 4; b++) {              /* blocks keep coming, every BLOCK_US */
        mb_host_time_us = t + (uint32_t)(b * BLOCK_US);
        mb_core_produce_pcm(pcm, BLOCK);
    }
    CHECK(stub_applied_n == 1 && stub_applied[0].sample >= 0, "which applies it in a later block");

    /* ... and takes over again once they stop. */
    stub_applied_n = 0;
    mb_host_time_us += 200000;
    ay_write(LEFT, 9, 0x06);
    mb_core_task();
    CHECK(stub_applied_n == 1 && stub_applied[0].sample == -1, "after the stream stops, writes apply at once again");
}

static void test_reset_from_the_reset_line(void) {
    /* Ctrl-Reset with a timer interrupt pending: the reset interrupt only asks (it could otherwise
     * land inside a step that then raises /IRQ again from cleared flags); Core 1 does the reset as
     * a piece of its own once the steps are done. */
    fresh();
    wr(LEFT, IER, 0xC0);
    wr(LEFT, ACR, 0x40);
    wr(LEFT, T1CL, 3); wr(LEFT, T1CH, 0);
    ticks(10);
    CHECK(mb_core_get_irq() && mb_diag.irq_line_asserted, "T1 interrupt pending before the reset");
    mb_core_request_reset();
    mb_host_cycles++;
    mb_core_tick_all(mb_host_cycles);             /* steps still due run first, whole */
    mb_diag.irq_line_asserted = true;             /* as a step finishing after the request leaves it */
    int level = -1;
    CHECK(mb_core_step_reset(&level) && level == 0, "the reset step drives /IRQ low (got %d)", level);
    CHECK(!mb_diag.irq_line_asserted && !mb_core_get_irq(), "no interrupt after the reset");
    CHECK(rd(LEFT, IER) == 0x80 && rd(LEFT, IFR) == 0 && rd(LEFT, ACR) == 0,
          "VIA registers reset (IER %02X IFR %02X ACR %02X)", rd(LEFT, IER), rd(LEFT, IFR), rd(LEFT, ACR));
    CHECK(ticks_until_ifr(LEFT, 0x40, 100) < 0, "no T1 interrupt afterwards");
    CHECK(!mb_reset_pending, "the request is cleared");
}

/* ---- SSI-263A speech chip ($Cn40-$Cn44; its A/!R pin drives CA1 of the right VIA) ---- */
enum { DURPHON = 0x40, INFLECT = 0x41, RATEINF = 0x42, CTRLAMP = 0x43, FILFREQ = 0x44 };
static uint64_t speech_us;
static uint64_t speech_time(void) { return speech_us; }
static void speech_after(uint32_t us) { speech_us += us; mb_core_task(); tick(); }

/* A chip out of power-down in 'mode' (DR1:DR0 as CTL falls), with the shortest frame (rate 15). */
static void speech_start(int mode) {
    fresh();
    mb_core_set_time_source(speech_time);
    speech_us = 5000000;
    mb_core_task();
    ssi263_bus_write(RATEINF, 0xF0);
    ssi263_bus_write(DURPHON, (uint8_t)(mode << 6));
    ssi263_bus_write(CTRLAMP, 0x7C);
    speech_after(0);
}

static void test_speech_phoneme_and_irq(void) {
    /* a frame is 4096 x (16 - rate) clocks of 1.022727 MHz: 4,005 us at rate 15 */
    speech_start(3);
    CHECK(mb_core_ssi263_is_active() && !(ssi263_bus_read(DURPHON) & 0x80), "speaking: D7 clear");
    wr(RIGHT, PCR, 0x00);
    wr(RIGHT, IER, 0x82);
    speech_after(4100);
    CHECK((ssi263_bus_read(DURPHON) & 0x80) && !mb_core_ssi263_is_active(), "phoneme over: D7 set");
    CHECK((rd(RIGHT, IFR) & 0x82) == 0x82 && mb_core_get_irq(), "and CA1 raised the interrupt");
    CHECK((rd(LEFT, IFR) & 0x7F) == 0, "on the right VIA only");
    wr(RIGHT, IFR, 0x02);

    /* The next phoneme shows busy at once, before Core 0 has seen the write; its length follows DUR */
    ssi263_bus_write(DURPHON, 0x00 | 0x0E);
    for (int reg = 0x40; reg < 0x48; reg++) {
        CHECK(!(ssi263_bus_read(reg) & 0x80), "busy as soon as it is written (register %02X)", reg);
    }
    speech_after(0);
    speech_after(15900);
    CHECK(mb_core_ssi263_is_active(), "DUR 0 lasts four frames: not over at 15.9 ms");
    speech_after(200);
    CHECK(!mb_core_ssi263_is_active() && (rd(RIGHT, IFR) & 0x02), "over at 16.1 ms");

    /* the other edge, for software that sets PCR bit 0 */
    wr(RIGHT, IFR, 0x02);
    wr(RIGHT, PCR, 0x01);
    ssi263_bus_write(DURPHON, 0xC0);
    speech_after(0);
    CHECK(rd(RIGHT, IFR) & 0x02, "PCR bit 0: the flag comes as the pin goes high (busy)");
}

static void test_speech_modes_and_power_down(void) {
    speech_start(1);                            /* frame timing: DUR doesn't lengthen it */
    ssi263_bus_write(DURPHON, 0x0E);
    speech_after(0);
    speech_after(4100);
    CHECK(!mb_core_ssi263_is_active(), "mode 1 ends after one frame");

    speech_start(0);                            /* A/R off: nothing to report */
    CHECK(!mb_core_ssi263_is_active(), "mode 0 times no phoneme");
    speech_after(100000);
    CHECK(!(ssi263_bus_read(DURPHON) & 0x80) && !(rd(RIGHT, IFR) & 0x02), "and never asks for the next");

    speech_start(3);
    speech_after(4100);
    CHECK(ssi263_bus_read(CTRLAMP) & 0x80, "ready");
    ssi263_bus_write(CTRLAMP, 0x80);
    speech_after(0);
    CHECK(!(ssi263_bus_read(CTRLAMP) & 0x80) && !mb_core_ssi263_is_active(), "power-down drops the request");
}

static void test_speech_queue_and_reset(void) {
    speech_start(3);
    uint32_t done = mb_ssi263.events_processed;
    for (int i = 0; i < SSI263_QUEUE_CAPACITY + 3; i++) {
        ssi263_bus_write(0x47, (uint8_t)i);     /* 5-7 are the filter register again */
    }
    CHECK(mb_ssi263.overflow_count == 3, "a full queue drops writes and counts them (%u)",
          (unsigned)mb_ssi263.overflow_count);
    speech_after(0);
    CHECK(mb_ssi263.events_processed - done == SSI263_QUEUE_CAPACITY &&
          mb_ssi263.regs[SSI263_REG_FILFREQ] == SSI263_QUEUE_CAPACITY - 1, "the rest are applied in order");

    ssi263_bus_write(FILFREQ, 0x55);
    mb_core_reset();
    speech_after(0);
    CHECK(mb_ssi263.regs[SSI263_REG_FILFREQ] == 0 && mb_ssi263.power_down && !mb_core_ssi263_is_active(),
          "a reset powers it down, and what was queued before it is dropped");
}

/* RMS of 'n' samples of the phoneme now in the chip; peak and any NaN in *peak */
static double speech_level(int n, float *peak) {
    double sum = 0;
    *peak = 0;
    for (int i = 0; i < n; i++) {
        float x = ssi263_render_sample(&mb_ssi263);
        if (!(x > -*peak && x < *peak)) *peak = x < 0 ? -x : x;
        sum += (double)x * x;
    }
    return sum / n;
}

static void test_speech_sound(void) {
    /* Not a check of how it sounds (there is no recording to compare with): that every phoneme makes
     * bounded sound or none, as the chip's table says, in both pitch modes. */
    static float out[256];
    for (int mode = 1; mode <= 3; mode += 2) {
        int voiced = 0, quiet = 0;
        for (int ph = 0; ph < SSI263_PHONEME_COUNT; ph++) {
            speech_start(mode);
            ssi263_bus_write(INFLECT, 0x52);
            ssi263_bus_write(FILFREQ, 0xE6);
            ssi263_bus_write(DURPHON, (uint8_t)ph);
            speech_after(0);
            float peak;
            double level = speech_level(706, &peak);        /* 16 ms: the whole phoneme */
            CHECK(peak <= 1.0f, "phoneme %02X stays within +-1 (peak %f)", ph, (double)peak);
            if (level > 1e-6) voiced++; else quiet++;
        }
        CHECK(voiced >= 60 && quiet >= 1, "mode %d: %d phonemes sound, %d are silent", mode, voiced, quiet);
    }
    ssi263_bus_write(CTRLAMP, 0x80);
    speech_after(0);
    float peak;
    speech_level(44100, &peak);                             /* the release dies away ... */
    ssi263_render_samples(&mb_ssi263, out, 256);
    int nonzero = 0;
    for (int i = 0; i < 256; i++) nonzero += out[i] != 0.0f;
    CHECK(ssi263_is_silent(&mb_ssi263) && nonzero == 0, "powered down: silent (%d samples are not)", nonzero);
    mb_core_set_time_source(NULL);
}

int main(void) {
    test_reset_state();
    test_ports_and_ddr();
    test_registers_read_back();
    test_ier_ifr();
    test_t1_documented_count();
    test_t1_one_shot();
    test_t1_free_run();
    test_t2_one_shot();
    test_full_range_timers();
    test_t1_sequence();
    test_t2_counts_on();
    test_flags_in_the_time_out_cycle();
    test_latch_change_next_period();
    test_one_shot_keeps_counting();
    test_catch_up_after_a_stall();
    test_count_wraps();
    test_power_up_counters();
    test_reset_from_the_reset_line();
    test_ay_write_read_all();
    test_ay_chips_independent();
    test_ay_reset_and_inactive();
    test_ay_writes_queued();
    test_ay_writes_timed();
    test_ay_writes_bursts();
    test_ay_writes_after_prefill();
    test_ay_writes_late_packet();
    test_ay_writes_stalled_renderer();
    test_ay_writes_idle_wrap();
    test_ay_writes_timeline_drift();
    test_ay_writes_without_renderer();
    test_speech_phoneme_and_irq();
    test_speech_modes_and_power_down();
    test_speech_queue_and_reset();
    test_speech_sound();
    printf("mb_core host tests: %d checks, %d failed, %d known difference(s) from the 6522 datasheet\n",
           checks, failures, known);
    return failures ? 1 : 0;
}
