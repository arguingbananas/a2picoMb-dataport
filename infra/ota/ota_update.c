/*
 * Copyright (c) 2026 a2picoMb-dataport
 *
 * SPDX-License-Identifier: MIT
 */

#include <string.h>

#include "ota.h"
#include "ota_update.h"
#include "monocypher-ed25519.h"

uint8_t ota_buffer[OTA_SECTOR] __attribute__((aligned(4)));
#define sector ota_buffer
static uint8_t first[OTA_SECTOR] __attribute__((aligned(4)));
static uint8_t head[OTA_HEAD];              // the first piece's SHA-256, the signature
static uint8_t due[OTA_DIGEST], next[OTA_DIGEST];       // SHA-256 of the piece that comes in, and of the one after
static uint32_t image, done, got;           // bytes: of the image (0: no update), of it done, of this part received
static bool right, ready;                   // right: the signature is

uint32_t ota_begin(uint32_t length) {
    uint32_t size;
    image = 0;
    if (!ota_slot(&size)) {
        return OTA_NO_SLOT;
    }
    if (length <= OTA_HEAD) {
        return OTA_BAD;
    }
    length -= OTA_HEAD;
    uint32_t before_last = (length - 1) / (OTA_SECTOR + OTA_DIGEST), last = length - before_last * (OTA_SECTOR + OTA_DIGEST);
    if (before_last == 0 || last > OTA_SECTOR || last % 256 != 0) {
        return OTA_BAD;
    }
    if (length - before_last * OTA_DIGEST > size) {
        return OTA_TOO_BIG;
    }
    if (ota_in_use()) {
        return OTA_BUSY;                    // writing the flash stops the sound for a moment, 100 times
    }
    image = length - before_last * OTA_DIGEST;
    done = got = 0;
    right = false;
    return OTA_OK;
}

static uint32_t piece(void) { return image - done < OTA_SECTOR ? image - done : OTA_SECTOR; }

// The bytes of the part that comes in: the head, or a piece and the next one's SHA-256
static uint32_t part(void) {
    return !right ? OTA_HEAD : done + piece() < image ? OTA_SECTOR + OTA_DIGEST : piece();
}

uint32_t ota_data(const uint8_t *data, uint32_t len) {
    if (image == 0) {
        return len;
    }
    uint32_t in_piece = right ? piece() : 0;
    uint8_t *to = !right ? head + got : got < in_piece ? sector + got : next + (got - in_piece);
    uint32_t n = (right && got < in_piece ? in_piece : part()) - got;
    n = n > len ? len : n;
    memcpy(to, data, n);
    got += n;
    return n;
}

static bool signature_right(void) {
    uint8_t text[sizeof OTA_SIGNED - 1 + 4 + OTA_DIGEST], *p = text + sizeof OTA_SIGNED - 1;
    memcpy(text, OTA_SIGNED, sizeof OTA_SIGNED - 1);
    for (int i = 0; i < 4; i++) {
        *p++ = (uint8_t)(image >> (8 * i));
    }
    memcpy(p, head, OTA_DIGEST);
    return crypto_ed25519_check(head + OTA_DIGEST, ota_key(), text, sizeof text) == 0;
}

// Writes a sector, unless it is there already. False: it didn't take.
static bool put(uint32_t offset, const uint8_t *data) {
    if (memcmp(ota_flash_read(offset), data, OTA_SECTOR) != 0) {
        ota_flash_write(offset, data);
    }
    return memcmp(ota_flash_read(offset), data, OTA_SECTOR) == 0;
}

// The version in the first sector's block for the boot ROM, as ota_version() has it. 0: none there
static uint32_t version_in(const uint8_t *p) {
    static const uint8_t block[4] = { 0xD3, 0xDE, 0xFF, 0xFF };         // PICOBIN_BLOCK_MARKER_START
    uint32_t at = 0;
    while (at + 4 <= OTA_SECTOR && memcmp(p + at, block, 4) != 0) {
        at += 4;
    }
    for (at += 4; at + 8 <= OTA_SECTOR; ) {
        uint32_t words = p[at] & 0x80 ? p[at + 1] | (uint32_t)p[at + 2] << 8 : p[at + 1];
        if (p[at] == 0x48) {                // PICOBIN_BLOCK_ITEM_1BS_VERSION: minor, then major
            return (uint32_t)p[at + 7] << 24 | (uint32_t)p[at + 6] << 16 | (uint32_t)p[at + 5] << 8 | p[at + 4];
        }
        if (p[at] == 0xFF || words == 0) {  // the last item
            break;
        }
        at += 4 * words;
    }
    return 0;
}

static uint32_t stop(uint32_t why) {
    image = 0;
    return why;
}

uint32_t ota_work(void) {
    if (image == 0) {
        return OTA_BAD;
    }
    if (got < part()) {
        return OTA_MORE;
    }
    if (ota_in_use()) {                     // it has begun since
        return stop(OTA_BUSY);
    }
    if (!right) {
        if (!signature_right()) {
            return stop(OTA_UNSIGNED);
        }
        right = true;
        got = 0;
        memcpy(due, head, OTA_DIGEST);
        return OTA_MORE;
    }
    sha256_t s;
    uint8_t is[OTA_DIGEST];
    uint32_t n = piece();
    sha256_start(&s);
    sha256_add(&s, sector, n);
    sha256_add(&s, next, got - n);
    sha256_end(&s, is);
    if (memcmp(is, due, OTA_DIGEST) != 0) {
        return stop(OTA_BAD);
    }
    memset(sector + n, 0xFF, OTA_SECTOR - n);
    if (done == 0) {
        if (version_in(sector) <= ota_version()) {
            return stop(OTA_OLD);
        }
        if (!ota_may_write()) {
            return stop(OTA_TOO_OFTEN);
        }
        ready = false;
        memcpy(first, sector, OTA_SECTOR);
        ota_flash_write(0, NULL);           // what was there can't be started any more
    } else if (!put(done, sector)) {
        return stop(OTA_BAD);
    }
    memcpy(due, next, OTA_DIGEST);
    done += n;
    got = 0;
    if (done < image) {
        return OTA_MORE;
    }
    if (!put(0, first)) {
        ota_flash_write(0, NULL);
        return stop(OTA_BAD);
    }
    ready = true;
    return stop(OTA_OK);
}

void ota_cancel(void) { image = 0; }

bool ota_ready(void) { return ready; }

// ---- SHA-256 (FIPS 180-4) ----

static uint32_t ror(uint32_t x, int n) { return x >> n | x << (32 - n); }

static void block(sha256_t *s) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++) {
        const uint8_t *p = s->block + 4 * i;
        w[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + (ror(a, 7) ^ ror(a, 18) ^ a >> 3) + w[i - 7] + (ror(b, 17) ^ ror(b, 19) ^ b >> 10);
    }
    memcpy(v, s->h, sizeof v);
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
        uint32_t t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof v[0]);
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) {
        s->h[i] += v[i];
    }
}

void sha256_start(sha256_t *s) {
    static const uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, h, sizeof h);
    s->length = 0;
}

void sha256_add(sha256_t *s, const uint8_t *data, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        s->block[s->length++ % 64] = data[i];
        if (s->length % 64 == 0) {
            block(s);
        }
    }
}

void sha256_end(sha256_t *s, uint8_t out[OTA_DIGEST]) {
    uint32_t bits = s->length * 8;          // (under 512 MB)
    uint8_t end[72] = { 0x80 };
    uint32_t pad = (119 - s->length % 64) % 64 + 1;     // up to 8 bytes short of a block
    for (int i = 0; i < 4; i++) {
        end[pad + 7 - i] = (uint8_t)(bits >> (8 * i));
    }
    sha256_add(s, end, pad + 8);
    for (int i = 0; i < 32; i++) {
        out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
    }
}
