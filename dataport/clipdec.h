// a2pc clip decoding (see tools/a2pc.py for the format). Plain C, no SDK: also
// built on the host for tests/test_clipdec.c.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define A2PC_FRAME 8192
#define A2PC_HEADER 16
typedef struct {
    const uint8_t *payload;
    uint32_t length;        // payload bytes
    uint32_t frames;
    uint32_t pos;           // next payload byte
    uint32_t frame;         // frames decoded since the start
    uint8_t version;        // 1: the card decodes it (a2pc_next); 2: the Apple II does (a2pd.py tokens)
} a2pc_t;
uint32_t a2pc_crc32(const uint8_t *p, size_t n);
// Running CRC: start with 0xFFFFFFFF, finish with ~.
uint32_t a2pc_crc32_update(uint32_t c, const uint8_t *p, size_t n);
// Check the header only (version 1 or 2) and set d up at frame 0; *crc gets the payload CRC it claims.
bool a2pc_header(a2pc_t *d, const uint8_t *clip, size_t size, uint32_t *crc);
// Check a whole version 1 clip (header + payload) and set d up at frame 0. False if it's not valid.
bool a2pc_open(a2pc_t *d, const uint8_t *clip, size_t size);
// XOR the next frame's changes into page (which holds the previous frame; all zeros before
// frame 0). Returns false on a malformed frame. After the last frame, starts again at frame 0:
// the caller must clear the page when a2pc_next reports wrapped.
bool a2pc_next(a2pc_t *d, uint8_t *page, bool *wrapped);
