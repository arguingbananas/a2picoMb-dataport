// Host test: decode an a2pc clip with clipdec.c and compare every frame with the raw clip.
//   cc -O2 -I../../dataport -o test_clipdec test_clipdec.c ../../dataport/clipdec.c && ./test_clipdec CLIP.a2pc RAW.bin
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "clipdec.h"

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); *n = ftell(f); rewind(f);
    uint8_t *b = malloc(*n);
    if (fread(b, 1, *n, f) != *n) { perror(path); exit(2); }
    fclose(f);
    return b;
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: test_clipdec CLIP.a2pc RAW.bin\n"); return 2; }
    size_t cn, rn;
    uint8_t *clip = slurp(argv[1], &cn), *raw = slurp(argv[2], &rn);
    a2pc_t d;
    if (!a2pc_open(&d, clip, cn)) { printf("FAIL: a2pc_open refused a good clip\n"); return 1; }
    static uint8_t page[A2PC_FRAME];
    int bad = 0;
    bool wrapped;
    for (uint32_t f = 0; f < 2 * d.frames; f++) {           // twice through: the loop must restart cleanly
        if (!a2pc_next(&d, page, &wrapped)) { printf("FAIL: frame %u malformed\n", f); return 1; }
        if (wrapped != (f == d.frames)) { printf("FAIL: wrapped flag at frame %u\n", f); return 1; }
        bad += memcmp(page, raw + (f % d.frames) * A2PC_FRAME, A2PC_FRAME) != 0;
    }
    clip[A2PC_HEADER + 100] ^= 1;                              // a damaged clip must be refused
    int refused = !a2pc_open(&d, clip, cn);
    clip[A2PC_HEADER + 100] ^= 1;
    int short_refused = !a2pc_open(&d, clip, cn - 1);          // so must a short one
    printf("%s: %u frames x2, %d wrong; damaged clip refused: %s; short clip refused: %s\n",
           argv[1], d.frames, bad, refused ? "yes" : "NO", short_refused ? "yes" : "NO");
    return (bad || !refused || !short_refused) ? 1 : 0;
}
