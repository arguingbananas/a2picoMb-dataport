// From a2pico-dataport (https://github.com/arguingbananas/a2pico-dataport, MIT), with the header
// check split from the CRC so the firmware can check a clip a piece at a time.
// SPDX-License-Identifier: MIT
#include <string.h>
#include "clipdec.h"

uint32_t a2pc_crc32_update(uint32_t c, const uint8_t *p, size_t n) {   // zlib's CRC-32, bit by bit
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return c;
}

uint32_t a2pc_crc32(const uint8_t *p, size_t n) {
    return ~a2pc_crc32_update(0xFFFFFFFFu, p, n);
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

bool a2pc_header(a2pc_t *d, const uint8_t *clip, size_t size, uint32_t *crc) {
    if (size < A2PC_HEADER || memcmp(clip, "A2PC", 4) != 0 || (clip[4] != 1 && clip[4] != 2)) {
        return false;
    }
    uint32_t frames = clip[6] | clip[7] << 8;
    uint32_t length = le32(clip + 8);
    if (frames == 0 || length > size - A2PC_HEADER) {
        return false;
    }
    *crc = le32(clip + 12);
    d->payload = clip + A2PC_HEADER;
    d->length = length;
    d->frames = frames;
    d->pos = 0;
    d->frame = 0;
    d->version = clip[4];
    return true;
}

bool a2pc_open(a2pc_t *d, const uint8_t *clip, size_t size) {
    uint32_t crc;
    return a2pc_header(d, clip, size, &crc) && d->version == 1 && a2pc_crc32(d->payload, d->length) == crc;
}

bool a2pc_next(a2pc_t *d, uint8_t *page, bool *wrapped) {
    *wrapped = false;
    if (d->frame == d->frames) {                            // loop the clip
        d->pos = 0;
        d->frame = 0;
        *wrapped = true;
        memset(page, 0, A2PC_FRAME);
    }
    uint32_t i = 0, pos = d->pos;
    while (i < A2PC_FRAME) {
        if (pos >= d->length) {
            return false;
        }
        uint8_t t = d->payload[pos++];
        if (t >= 0x80) {
            i += t - 0x7Fu;
        } else {
            uint32_t n = t + 1u;
            if (pos + n > d->length || i + n > A2PC_FRAME) {
                return false;
            }
            for (uint32_t k = 0; k < n; k++) {
                page[i + k] ^= d->payload[pos + k];
            }
            pos += n;
            i += n;
        }
    }
    if (i != A2PC_FRAME) {
        return false;
    }
    d->pos = pos;
    d->frame++;
    return true;
}
