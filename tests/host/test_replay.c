/*
 * Replay test: recorded Mockingboard music played through the firmware's own code, compared with a
 * known good result.
 *
 * Each recording in tests/replay (*.mbw, made by make_recordings.py) is a list of AY register writes
 * with the 6502 cycle each was made in. The test makes the Apple II's bus writes for each one (the
 * six VIA stores of the Mockingboard protocol: register number, latch, inactive, value, write,
 * inactive), hands them to mb_core_bus_write() at their cycle and time, and renders the audio with
 * mb_core_produce_pcm() as the USB and Bluetooth backends do, so the VIA, the AY register protocol,
 * the timed write queue and its timeline, ay_audio.c and ayumi all take part. Only the resampler to
 * 48 kHz (USB) and the SBC encoder (Bluetooth) are left out: the 44.1 kHz stereo PCM is compared.
 *
 * Each recording is rendered on three schedules: "usb", a 64-sample block every 1.45 ms; "usb-jitter",
 * the same with each block up to 0.8 ms late and a 30 ms stall with a burst of blocks to catch up
 * every 300 blocks; "bt", 7 x 128-sample frames begun together (mb_core_begin_render) every 20.3 ms,
 * up to 2 ms late.
 *
 * The known good result is in tests/replay/golden/<recording>-<schedule>.txt: a CRC-32 of the
 * whole output and, for every 4096 samples (93 ms), a CRC-32 and the RMS level of each channel. The
 * output must match exactly. When it doesn't, the test says where it first differs and by how much,
 * and `--wav DIR` writes the output for listening.
 *
 * A change meant to change the sound (a synthesis fix, say) regenerates the files with `--update`
 * and says why in its commit; tests/README.md says how they were checked against the card.
 *
 *     make -C tests/host                                   (runs it with the other host tests)
 *     tests/host/test_replay [--update] [--wav DIR] [RECORDINGS_DIR]
 *
 * SPDX-License-Identifier: MIT
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mb_core.h"

uint32_t mb_host_time_us;
uint32_t mb_host_cycles;

#define CLOCK      1022727.0           /* Apple II PHI0, Hz */
#define RATE       44100.0
#define CHUNK      4096                /* samples per line of a golden file */
#define T0_US      16000000u           /* start of the timeline: wraps 2^32 in 1/256 us 0.8 s in */
#define C0_CYCLES  0xFFFF0000u         /* start of the cycle count: wraps 2^32 at once */
#define LEAD_US    3000.0              /* the first block is rendered this long after the start */

enum { ORB = 0, ORA = 1, DDRB = 2, DDRA = 3 };

/* ---- the recording, as bus writes ---- */

typedef struct { double cycle; uint8_t off, val; } bus_write_t;

static bus_write_t *bw;
static size_t bw_n, bw_cap;

static void put(double cycle, int chip, int reg, uint8_t v) {
    if (bw_n == bw_cap) {
        bw_cap = bw_cap ? bw_cap * 2 : 4096;
        bw = realloc(bw, bw_cap * sizeof *bw);
        if (!bw) { perror("realloc"); exit(2); }
    }
    bw[bw_n++] = (bus_write_t){cycle, (uint8_t)((chip ? 0x80 : 0x00) | reg), v};
}

static int load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return -1; }
    static uint8_t buf[1 << 20];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (n < 4 || memcmp(buf, "MBW1", 4) != 0) { fprintf(stderr, "%s: not an MBW1 file\n", path); return -1; }
    bw_n = 0;
    for (int chip = 0; chip < 2; chip++) {            /* the player's set-up: both ports output */
        put(-200 + chip * 20, chip, DDRA, 0xFF);
        put(-190 + chip * 20, chip, DDRB, 0xFF);
    }
    double t = 0;
    size_t i = 4;
    while (i < n) {
        uint32_t d = 0;
        int shift = 0;
        while (i < n) {
            uint8_t b = buf[i++];
            d |= (uint32_t)(b & 0x7F) << shift;
            shift += 7;
            if (!(b & 0x80)) break;
        }
        if (i >= n) { fprintf(stderr, "%s: cut short\n", path); return -1; }
        t += d;
        uint8_t cr = buf[i++];
        int chip = (cr >> 4) & 1;
        if (cr & 0x80) {                              /* reset through ORB, then inactive */
            put(t, chip, ORB, 0x00);
            put(t + 6, chip, ORB, 0x04);
            continue;
        }
        if (i >= n) { fprintf(stderr, "%s: cut short\n", path); return -1; }
        uint8_t v = buf[i++];
        put(t, chip, ORA, cr & 0x0F);                 /* LDA #reg / STA ORA ... six stores 6 cycles apart */
        put(t + 6, chip, ORB, 0x07);
        put(t + 12, chip, ORB, 0x04);
        put(t + 18, chip, ORA, v);
        put(t + 24, chip, ORB, 0x06);
        put(t + 30, chip, ORB, 0x04);
    }
    return 0;
}

static double write_us(const bus_write_t *w) { return w->cycle * 1e6 / CLOCK; }

/* ---- render schedules ---- */

typedef enum { SCHED_USB, SCHED_USB_JITTER, SCHED_BT } sched_t;
static const char *sched_name[] = {"usb", "usb-jitter", "bt"};

static uint32_t lcg;
static double rnd(void) { lcg = lcg * 1103515245u + 12345u; return ((lcg >> 8) & 0xFFFF) / 65536.0; }

static int16_t *render(sched_t s, long *n_out) {
    double end_us = write_us(&bw[bw_n - 1]) + 50000.0;
    long total = (long)(end_us * RATE / 1e6);
    int per_call = s == SCHED_BT ? 128 : 64;
    int per_burst = s == SCHED_BT ? 7 : 1;
    long bursts = (total + per_call * per_burst - 1) / (per_call * per_burst);
    total = bursts * per_call * per_burst;
    int16_t *pcm = malloc((size_t)total * 2 * sizeof *pcm);
    if (!pcm) { perror("malloc"); exit(2); }

    mb_host_cycles = C0_CYCLES;
    mb_host_time_us = T0_US;
    /* mb_core.c's render timeline is left from the run before; time starting again at T0_US looks to
     * it like a long pause, so the first block places it afresh, as after a pause on the card */
    mb_core_init();
    mb_core_audio_init();
    lcg = 1;

    size_t next = 0;
    double last_at = 0;
    long done = 0;
    for (long b = 0; b < bursts; b++) {
        double at = LEAD_US + (double)b * per_call * per_burst * 1e6 / RATE;
        if (s == SCHED_USB_JITTER) {
            long k = b % 300;
            if (b >= 300 && k < 20) {
                at = LEAD_US + (double)(b - k + 20) * 64 * 1e6 / RATE + 3000;   /* stalled, then a burst */
            } else {
                at += 800 * rnd();
            }
        } else if (s == SCHED_BT) {
            at += 2000 * rnd();
        }
        if (at < last_at) at = last_at;
        last_at = at;
        for (; next < bw_n && write_us(&bw[next]) <= at; next++) {   /* the 6502's writes until now */
            mb_host_cycles = C0_CYCLES + (uint32_t)(int64_t)bw[next].cycle;
            mb_host_time_us = T0_US + (uint32_t)(int64_t)floor(write_us(&bw[next]));
            mb_core_bus_write(bw[next].off, bw[next].val, mb_host_cycles);
        }
        mb_host_time_us = T0_US + (uint32_t)(int64_t)floor(at);
        mb_host_cycles = C0_CYCLES + (uint32_t)(int64_t)floor(at * CLOCK / 1e6);
        mb_core_task();
        if (per_burst > 1) mb_core_begin_render(per_call * per_burst);
        for (int c = 0; c < per_burst; c++) {
            mb_core_produce_pcm(pcm + done * 2, per_call);
            done += per_call;
        }
    }
    *n_out = total;
    return pcm;
}

/* ---- the comparison ---- */

static uint32_t crc32(uint32_t crc, const void *data, size_t n) {
    const uint8_t *p = data;
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

typedef struct { uint32_t crc; int rms_l, rms_r; } chunk_t;

static void summarize(const int16_t *pcm, long n, chunk_t *c, long nc, uint32_t *whole) {
    *whole = crc32(0, pcm, (size_t)n * 4);
    for (long k = 0; k < nc; k++) {
        long a = k * CHUNK, m = (a + CHUNK <= n ? CHUNK : n - a);
        double sl = 0, sr = 0;
        for (long i = a; i < a + m; i++) {
            sl += (double)pcm[2 * i] * pcm[2 * i];
            sr += (double)pcm[2 * i + 1] * pcm[2 * i + 1];
        }
        c[k] = (chunk_t){crc32(0, pcm + 2 * a, (size_t)m * 4), (int)lround(sqrt(sl / m)), (int)lround(sqrt(sr / m))};
    }
}

/* The share of pieces of CHUNK samples with no sound, on the quieter channel. Every recording plays
 * on both chips from start to end (the drums of samples.mbw die away between beats, so about half
 * of its left channel's pieces are quiet); far more than that means the output is broken, and it is
 * never written as known good. */
static double quiet_share(const int16_t *pcm, long n) {
    long quiet[2] = {0, 0}, pieces = 0;
    for (long a = 0; a < n; a += CHUNK, pieces++) {
        int loud[2] = {0, 0};
        for (long i = a; i < a + CHUNK && i < n; i++) {
            if (abs(pcm[2 * i]) > 100) loud[0] = 1;
            if (abs(pcm[2 * i + 1]) > 100) loud[1] = 1;
        }
        quiet[0] += !loud[0];
        quiet[1] += !loud[1];
    }
    return (double)(quiet[0] > quiet[1] ? quiet[0] : quiet[1]) / pieces;
}

static void write_wav(const char *path, const int16_t *pcm, long n) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    uint32_t data = (uint32_t)n * 4, u32;
    uint16_t u16;
    fwrite("RIFF", 1, 4, f); u32 = 36 + data; fwrite(&u32, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f); u32 = 16; fwrite(&u32, 4, 1, f);
    u16 = 1; fwrite(&u16, 2, 1, f); u16 = 2; fwrite(&u16, 2, 1, f);
    u32 = 44100; fwrite(&u32, 4, 1, f); u32 = 44100 * 4; fwrite(&u32, 4, 1, f);
    u16 = 4; fwrite(&u16, 2, 1, f); u16 = 16; fwrite(&u16, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    fwrite(pcm, 4, (size_t)n, f);       /* little-endian hosts only, like the rest of this test */
    fclose(f);
}

/* 0: matches; 1: differs; -1: no golden file (or unreadable) */
static int compare(const char *gpath, const int16_t *pcm, long n, const char *label) {
    long nc = (n + CHUNK - 1) / CHUNK;
    chunk_t *c = malloc((size_t)nc * sizeof *c);
    uint32_t whole;
    summarize(pcm, n, c, nc, &whole);
    FILE *f = fopen(gpath, "r");
    if (!f) { free(c); return -1; }
    char line[256];
    long gn = -1;
    unsigned gwhole = 0;
    int result = 0, shown = 0, differ = 0, worst_d = 0;
    long k = 0, worst_k = -1;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "# samples %ld crc %x", &gn, &gwhole) == 2) continue;
        if (line[0] == '#' || line[0] == '\n') continue;
        double ms;
        unsigned gcrc;
        int gl, gr;
        if (sscanf(line, "%lf %x %d %d", &ms, &gcrc, &gl, &gr) != 4) continue;
        if (k >= nc) { k++; continue; }
        if (gcrc != c[k].crc) {
            differ++;
            int d = abs(gl - c[k].rms_l) > abs(gr - c[k].rms_r) ? abs(gl - c[k].rms_l) : abs(gr - c[k].rms_r);
            if (d >= worst_d) { worst_d = d; worst_k = k; }
            if (shown++ < 3) {
                printf("  %s: differs at %.0f-%.0f ms: RMS left %d (known good %d), right %d (%d)\n", label,
                       ms, ms + CHUNK * 1000.0 / RATE, c[k].rms_l, gl, c[k].rms_r, gr);
            }
        }
        k++;
    }
    fclose(f);
    if (gn != n || k != nc) {
        printf("  %s: %ld samples, known good %ld\n", label, n, gn);
        result = 1;
    }
    if (differ) {
        printf("  %s: %d of %ld pieces of %d samples differ; the largest RMS change, %d, at %.0f ms\n", label,
               differ, nc, CHUNK, worst_d, worst_k * CHUNK * 1000.0 / RATE);
        result = 1;
    } else if (whole != gwhole) {
        printf("  %s: whole-output CRC %08x, known good %08x\n", label, whole, gwhole);
        result = 1;
    }
    free(c);
    return result;
}

static void save_golden(const char *gpath, const int16_t *pcm, long n, const char *rec, const char *sch) {
    long nc = (n + CHUNK - 1) / CHUNK;
    chunk_t *c = malloc((size_t)nc * sizeof *c);
    uint32_t whole;
    summarize(pcm, n, c, nc, &whole);
    FILE *f = fopen(gpath, "w");
    if (!f) { perror(gpath); exit(2); }
    fprintf(f, "# Known good output of tests/host/test_replay.c: %s.mbw on the \"%s\" schedule.\n", rec, sch);
    fprintf(f, "# Regenerate with test_replay --update only for a change meant to change the sound.\n");
    fprintf(f, "# samples %ld crc %08x\n", n, whole);
    fprintf(f, "# ms crc32 rms_left rms_right, every %d samples (44.1 kHz stereo, 16-bit)\n", CHUNK);
    for (long k = 0; k < nc; k++) {
        fprintf(f, "%.1f %08x %d %d\n", k * CHUNK * 1000.0 / RATE, c[k].crc, c[k].rms_l, c[k].rms_r);
    }
    fclose(f);
    free(c);
}

int main(int argc, char **argv) {
    const char *dir = "../replay", *wav = NULL;
    int update = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--update")) update = 1;
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav = argv[++i];
        else if (argv[i][0] == '-') { fprintf(stderr, "usage: %s [--update] [--wav DIR] [DIR]\n", argv[0]); return 2; }
        else dir = argv[i];
    }
    static const char *recs[] = {"tune", "groove", "samples"};
    int checks = 0, failures = 0;
    printf("replay: recorded music through mb_core, ay_audio and ayumi\n");
    for (size_t r = 0; r < sizeof recs / sizeof *recs; r++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s.mbw", dir, recs[r]);
        if (load(path) != 0) return 2;
        for (int s = 0; s < 3; s++) {
            long n;
            int16_t *pcm = render((sched_t)s, &n);
            char label[64], gpath[1024];
            snprintf(label, sizeof label, "%s/%s", recs[r], sched_name[s]);
            snprintf(gpath, sizeof gpath, "%s/golden/%s-%s.txt", dir, recs[r], sched_name[s]);
            if (wav) {
                char wpath[1024];
                snprintf(wpath, sizeof wpath, "%s/%s-%s.wav", wav, recs[r], sched_name[s]);
                write_wav(wpath, pcm, n);
            }
            checks++;
            double quiet = quiet_share(pcm, n);
            if (quiet > 0.6) {
                printf("  FAIL %s: %.0f%% of it is silent on a channel\n", label, quiet * 100);
                failures++;
                free(pcm);
                continue;
            }
            if (update) {
                save_golden(gpath, pcm, n, recs[r], sched_name[s]);
                printf("  %s: %.2f s written to %s\n", label, n / RATE, gpath);
            } else {
                int res = compare(gpath, pcm, n, label);
                if (res < 0) { printf("  FAIL %s: no known good result (%s)\n", label, gpath); failures++; }
                else if (res > 0) { printf("  FAIL %s differs from the known good result\n", label); failures++; }
            }
            free(pcm);
        }
    }
    printf("replay: %d checks, %d failed%s\n", checks, failures, update ? " (known good results written)" : "");
    return failures ? 1 : 0;
}
