/*
 * Host tests for a firmware update over the network (infra/ota/ota_update.c through dataport/dp_net.c),
 * with the flash in an array: whole, cut off anywhere, damaged, refused, signed wrongly or not at all. The first sector must never
 * be there unless all the rest is.
 *   make -C tests/host
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dataport.h"
#include "dp_net.h"
#include "ota.h"
#include "ota_update.h"
#include "monocypher-ed25519.h"
#undef printf                               // (dp_stubs silences the firmware's, not the test's)

uint32_t dp_test_bus;
void dp_test_hook(int where) { (void)where; }
static int checks, failures;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)

#define SLOT (25 * OTA_SECTOR)
static uint8_t public[32];
const uint8_t *ota_key(void) { return public; }
static uint8_t private[64];
static uint8_t flash[SLOT], image[SLOT + 256], reply[DPN_HEADER];
static bool have_slot = true, in_use, wear_out;
static int begins = -1, allowed = 1 << 30;      // begins: the Apple II plays after so many writes
static int restarts, writes, early;             // early: first sector written before the others were right
static uint32_t image_len;

bool ota_slot(uint32_t *size) { *size = SLOT; return have_slot; }
bool ota_in_use(void) { return in_use; }
bool ota_may_write(void) { return allowed-- > 0; }
uint32_t ota_version(void) { return 1 << 16 | 7; }
uint32_t ota_state(void) { return 1 | 1 << 8; }
void ota_restart(void) { restarts++; }
const uint8_t *ota_flash_read(uint32_t offset) { return flash + offset; }
void ota_flash_write(uint32_t offset, const uint8_t *sector) {
    CHECK(offset % OTA_SECTOR == 0 && offset < SLOT, "write at %u", offset);
    writes++;
    if (writes == begins) in_use = true;
    memset(flash + offset, 0xFF, OTA_SECTOR);
    if (!sector) return;
    if (offset == 0 && memcmp(flash + OTA_SECTOR, image + OTA_SECTOR, image_len - OTA_SECTOR)) early++;
    memcpy(flash + offset, sector, OTA_SECTOR);
    if (wear_out && offset == 3 * OTA_SECTOR) flash[offset + 5] ^= 1;
}

static void le32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = v >> (8 * i); }
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static bool blank(void) { for (uint32_t i = 0; i < OTA_SECTOR; i++) if (flash[i] != 0xFF) return false; return true; }

/* One connection: a request and up to 'n' bytes, 'piece' at a time. Returns the result, or -1: no answer */
static int talk(char cmd, uint32_t length, const uint8_t *data, uint32_t n, uint32_t piece) {
    uint8_t head[DPN_HEADER] = { 'A', '2', 'D', 'N', 1, (uint8_t)cmd };
    le32(head + 8, length);
    dpn_open();
    CHECK(dpn_data(head, sizeof head) == sizeof head, "header");
    uint32_t at = 0;
    for (int i = 0; i < 200; i++) {
        while (at < n) {
            uint32_t k = n - at < piece ? n - at : piece, took = dpn_data(data + at, k);
            CHECK(took <= k, "took %u", took);
            if (!took) break;                       // it checks what it has first: offered again
            at += took;
        }
        if (dpn_reply(reply)) { dpn_close(); return reply[5]; }
        dp_net_step();
    }
    dpn_close();
    dpn_reply(reply);
    return -1;
}

static void make_key(uint8_t *secret, uint8_t *its_public) {
    uint8_t seed[32];
    for (int i = 0; i < 32; i++) seed[i] = rand();
    crypto_ed25519_key_pair(secret, its_public, seed);
}

static uint32_t sent(uint32_t len) { return OTA_HEAD + len + (len - 1) / OTA_SECTOR * 32; }     // bytes of a message
#define AT(i) (OTA_HEAD + (i) + (i) / OTA_SECTOR * 32)                                          // the image's byte i in it

static void sign(uint8_t *head, const uint8_t *key, uint32_t len) {         // the first SHA-256 is there already
    enum { PREFIX = sizeof OTA_SIGNED - 1 };
    uint8_t text[PREFIX + 4 + 32];
    memcpy(text, OTA_SIGNED, PREFIX);
    le32(text + PREFIX, len);
    memcpy(text + PREFIX + 4, head, 32);
    crypto_ed25519_sign(head + 32, key, text, sizeof text);
}

static void lay_out(uint8_t *m, const uint8_t *from, uint32_t len) {        // the pieces, last first
    for (uint32_t at = (len - 1) / OTA_SECTOR * OTA_SECTOR, end = 1; end; at -= OTA_SECTOR) {
        uint32_t n = len - at < OTA_SECTOR ? len - at : OTA_SECTOR;
        sha256_t s;
        memcpy(m + AT(at), from + at, n);
        sha256_start(&s);
        sha256_add(&s, m + AT(at), at + n < len ? n + 32 : n);
        sha256_end(&s, at ? m + AT(at) - 32 : m);
        end = at;
    }
}

// The boot ROM's block, with a version, as the SDK lays it out
static void version(uint8_t *to, int major, int minor) {
    static const uint8_t block[] = { 0xD3, 0xDE, 0xFF, 0xFF, 0x42, 1, 0x21, 0x90, 0x48, 2, 0, 0, 0, 0, 0, 0,
                                     0xFF, 3, 0, 0, 0, 0, 0, 0, 0x79, 0x35, 0x12, 0xAB };
    memcpy(to + 256, block, sizeof block);
    to[268] = minor, to[269] = minor >> 8, to[270] = major, to[271] = major >> 8;
}

static uint8_t *message(uint32_t len) {
    static uint8_t m[SLOT + 4096];
    lay_out(m, image, len);
    sign(m, private, len);
    image_len = len;
    return m;
}

static uint8_t *image_changed(uint8_t *m, uint32_t len) {      // a new, signed image
    for (uint32_t i = 0; i < len; i += 1000) image[i]++;
    lay_out(m, image, len);
    sign(m, private, len);
    return m;
}

// Refused, and what is in the slot left alone
static void refused(const uint8_t *m, uint32_t n, uint32_t send, const char *what) {
    memset(flash, 0x55, sizeof flash);
    writes = 0;
    CHECK(talk('F', sent(n), m, send, 1460) == OTA_UNSIGNED, "%s", what);
    CHECK(!writes, "%s: %d writes", what, writes);
}

static void test_signature(void) {
    // key, digest and signature made with openssl by tools/dpwifi.py: the image is 8448 bytes, i * 7, with version 1.8
    static const uint8_t key[32] = {
        0xa1, 0x47, 0xeb, 0x4e, 0xbc, 0x8b, 0x30, 0x42, 0xdd, 0x03, 0x70, 0x49, 0x84, 0xb9, 0x18, 0x20,
        0xaa, 0x5b, 0x41, 0x8a, 0xce, 0x7c, 0xf3, 0xc2, 0x72, 0x24, 0x27, 0xad, 0x0b, 0xb3, 0x5e, 0x8b };
    static const uint8_t made[OTA_HEAD] = {
        0xbb, 0x80, 0xcb, 0x17, 0x47, 0xcc, 0xe7, 0x6e, 0x92, 0x79, 0x10, 0x1a, 0x29, 0x5e, 0x97, 0x0f,
        0x66, 0x9e, 0xd6, 0x3e, 0xf6, 0xae, 0xd5, 0x9c, 0xdc, 0x27, 0xc6, 0x97, 0xdb, 0x88, 0x66, 0x72,
        0xfd, 0xb8, 0xc9, 0x54, 0x4f, 0x77, 0xd4, 0xd6, 0xaf, 0xdf, 0x4f, 0xf1, 0x5d, 0x64, 0x2a, 0xcb,
        0xa9, 0x06, 0x48, 0x19, 0x0a, 0x99, 0x46, 0x5a, 0x52, 0xcf, 0x7f, 0xbe, 0xab, 0xf4, 0x9f, 0xc7,
        0xa3, 0xfb, 0x91, 0x25, 0xe2, 0x2c, 0x10, 0xab, 0x4a, 0x75, 0x39, 0x3b, 0xe1, 0xc4, 0x2e, 0xad,
        0x3c, 0xb7, 0x42, 0x8c, 0x01, 0x8c, 0xc9, 0xb4, 0x5a, 0xba, 0x68, 0x9a, 0xc5, 0x31, 0xbf, 0x07 };
    enum { LEN = 2 * OTA_SECTOR + 256 };
    static uint8_t m[OTA_HEAD + LEN + 64], other_image[LEN], ours[32];
    memcpy(ours, public, 32);
    memcpy(public, key, 32);
    for (uint32_t i = 0; i < LEN; i++) other_image[i] = i * 7;
    version(other_image, 1, 8);
    lay_out(m, other_image, LEN);
    CHECK(!memcmp(m, made, 32), "the same first SHA-256");
    memcpy(m, made, OTA_HEAD);
    image_len = OTA_SECTOR;                         // (not the usual image: nothing for 'early' to compare)
    CHECK(talk('F', sizeof m, m, sizeof m, 1460) == DPN_OK && !memcmp(flash, other_image, LEN), "openssl's signature");
    memcpy(public, ours, 32);
    CHECK(talk('R', 0, NULL, 0, 1) == OTA_OK, "it can be started");

    refused(m, LEN, sizeof m, "another key's signature");
    CHECK(talk('R', 0, NULL, 0, 1) == OTA_OK, "a refused one doesn't take the good one's place");
    uint32_t n = 5 * OTA_SECTOR;
    uint8_t *good = message(n), other[64], others_public[32], keep[OTA_HEAD];
    memcpy(keep, good, OTA_HEAD);
    for (uint32_t i = 0; i < OTA_HEAD; i++) {                   // any byte of the digest or the signature
        good[i] ^= 1 << i % 8;
        refused(good, n, i % 2 ? OTA_HEAD : n + OTA_HEAD, "a changed head");
        good[i] ^= 1 << i % 8;
    }
    memset(good + 32, 0, 64);
    refused(good, n, n + OTA_HEAD, "zeros");
    memset(good + 32, 0xFF, 64);
    refused(good, n, n + OTA_HEAD, "ones");
    make_key(other, others_public);
    sign(good, other, n);
    refused(good, n, n + OTA_HEAD, "signed by someone else");
    crypto_ed25519_sign(good + 32, private, good, 32);
    refused(good, n, n + OTA_HEAD, "the bare digest signed, for something else than this");
    memcpy(good, keep, OTA_HEAD);
    // a right head with other lengths: longer (to fill the slot with rubbish), shorter by a piece
    refused(good, SLOT, sent(n), "a longer image than the one signed");
    refused(good, n - OTA_SECTOR, sent(n - OTA_SECTOR), "a shorter one");
    // pieces that aren't the signed ones: none is ever written
    for (uint32_t at = 0; at < n; at += OTA_SECTOR) {
        good[AT(at) + 100] ^= 1;
        memset(flash, 0x55, sizeof flash);
        writes = 0;
        CHECK(talk('F', sent(n), good, sent(n), 1460) == OTA_BAD, "piece %u changed", at);
        CHECK(writes == (int)(at / OTA_SECTOR), "%d writes with piece %u changed", writes, at);
        CHECK(!at || blank(), "can't be started");
        for (uint32_t i = at ? at : 0; i < SLOT; i++) if (flash[i] != 0x55) { CHECK(0, "written at %u", i); break; }
        good[AT(at) + 100] ^= 1;
    }
    CHECK(talk('F', sent(n), good, sent(n), 1460) == OTA_OK, "and right again");
    writes = 0;
    CHECK(talk('F', sent(n), good, sent(n), 1460) == OTA_OK && writes == 2, "the same again wears one sector: %d", writes);
    begins = 3;                                                 // the Apple II begins to play during it
    writes = 0;
    CHECK(talk('F', sent(n), image_changed(good, n), sent(n), 1460) == OTA_BUSY && writes < 4 && blank(), "stopped after %d writes", writes);
    in_use = false;
    begins = -1;
    good = message(n);
    allowed = 0;
    writes = 0;
    CHECK(talk('F', sent(n), good, sent(n), 1460) == OTA_TOO_OFTEN && !writes, "too many updates");
    allowed = 1 << 30;
}

static void test_version(void) {               // the card runs 1.7
    static const struct { int major, minor, result; } v[] = {
        { 1, 6, OTA_OLD }, { 1, 7, OTA_OLD }, { 0, 0xFFFF, OTA_OLD }, { 1, 8, OTA_OK }, { 1, 256, OTA_OK }, { 2, 0, OTA_OK } };
    uint32_t n = 3 * OTA_SECTOR;
    for (unsigned i = 0; i < sizeof v / sizeof *v; i++) {
        version(image, v[i].major, v[i].minor);
        memset(flash, 0x55, sizeof flash);
        writes = 0;
        CHECK(talk('F', sent(n), message(n), sent(n), 1460) == v[i].result, "version %d.%d", v[i].major, v[i].minor);
        CHECK(!writes == (v[i].result != OTA_OK), "version %d.%d: %d writes", v[i].major, v[i].minor, writes);
    }
    static const struct { int at, is; const char *what; } odd[] = {
        { 256, 0, "no block" }, { 264, 0xFF, "the last item before the version" }, { 261, 0, "an item of no length" },
        { 264, 0xC8, "a longer kind of item" } };
    for (unsigned i = 0; i < sizeof odd / sizeof *odd; i++) {
        version(image, 1, 8);
        image[odd[i].at] = odd[i].is;
        writes = 0;
        CHECK(talk('F', sent(n), message(n), sent(n), 1460) == OTA_OLD && !writes, "%s", odd[i].what);
    }
    version(image, 1, 8);
    memmove(image + OTA_SECTOR - 12, image + 256, 12);          // cut off by the sector's end
    image[256] = 0;
    CHECK(talk('F', sent(n), message(n), sent(n), 1460) == OTA_OLD, "a version past the sector");
    version(image, 1, 8);
}

static void test_sha(void) {
    static const struct { const char *text; int times; const char *is; } known[] = {     // FIPS 180-4 examples
        { "", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
        { "abc", 1, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
        { "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1,
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1" },
        { "a", 1000000, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0" },
    };
    for (unsigned k = 0; k < sizeof known / sizeof *known; k++) {
        sha256_t s;
        uint8_t d[32];
        char hex[65];
        sha256_start(&s);
        for (int i = 0; i < known[k].times; i++) sha256_add(&s, (const uint8_t *)known[k].text, strlen(known[k].text));
        sha256_end(&s, d);
        for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", d[i]);
        CHECK(!strcmp(hex, known[k].is), "example %u: %s", k, hex);
    }
}

int main(void) {
    CHECK(dp_info.features == (DP_FEATURE_WIFI | DP_FEATURE_UPDATES | DP_FEATURE_COMMANDS | DP_FEATURE_PROGRAMS) && dp_info.update[0] == (300 & 0xFF) && dp_info.update[1] == 300 >> 8,
          "$Cn15, $Cn18: Wi-Fi, updates and their version");
    test_sha();
    srand(1);
    for (uint32_t i = 0; i < sizeof image; i++) image[i] = rand();
    version(image, 1, 8);
    make_key(private, public);

    CHECK(talk('R', 0, NULL, 0, 1) == OTA_BAD && !restarts, "nothing to start yet");
    CHECK(talk('I', 0, NULL, 0, 1) == DPN_OK && get32(reply + 8) == 0x10007 && get32(reply + 12) == 0x101, "info");

    static const uint32_t lengths[] = { 2 * OTA_SECTOR, 5 * OTA_SECTOR + 256, SLOT - 256, SLOT };
    static const uint32_t pieces[] = { 1, 536, 1460, 5000 };
    for (int l = 0; l < 4; l++) for (int p = 0; p < 4; p++) {
        uint32_t n = lengths[l];
        memset(flash, 0x55, sizeof flash);
        restarts = 0;
        CHECK(talk('F', sent(n), message(n), sent(n), pieces[p]) == OTA_OK, "%u bytes by %u", n, pieces[p]);
        CHECK(!memcmp(flash, image, n), "written right");
        CHECK(get32(reply + 8) == sent(n), "count %u", get32(reply + 8));
        CHECK(!restarts, "not started unasked");
        CHECK(talk('R', 0, NULL, 0, 1) == OTA_OK && restarts == 1, "started");
    }

    uint32_t n = 9 * OTA_SECTOR + 512;
    uint8_t *m = message(n);
    for (uint32_t cut = 0; cut < sent(n); cut += cut < OTA_HEAD || cut > sent(n) - 3 ? 1 : 977) {        // the computer goes away
        memset(flash, 0x55, sizeof flash);
        CHECK(talk('F', sent(n), m, cut, 1460) == -1, "no answer after %u", cut);
        if (cut < AT(OTA_SECTOR)) {
            CHECK(flash[0] == 0x55, "nothing written after %u", cut);
            continue;
        }
        CHECK(blank(), "nothing to start after %u", cut);
        CHECK(talk('R', 0, NULL, 0, 1) == OTA_BAD, "not startable after %u", cut);
    }
    for (int i = 0; i < 60; i++) {                                              // a bit wrong, anywhere
        uint32_t at = AT(OTA_SECTOR) + (uint32_t)rand() % (sent(n) - AT(OTA_SECTOR));
        m[at] ^= 1 << i % 8;
        restarts = 0;
        CHECK(talk('F', sent(n), m, sent(n), 1460) == OTA_BAD, "damaged at %u", at);
        CHECK(blank() && talk('R', 0, NULL, 0, 1) == OTA_BAD && !restarts, "damaged at %u can't be started", at);
        m[at] ^= 1 << i % 8;
    }
    memset(flash, 0x55, sizeof flash);
    wear_out = true;
    early = 0;
    CHECK(talk('F', sent(n), m, sent(n), 1460) == OTA_BAD && blank() && !early, "a flash sector that doesn't take");
    wear_out = false;

    CHECK(talk('F', sent(n), m, sent(n), 1460) == OTA_OK, "good again");
    in_use = true;
    restarts = 0;
    CHECK(talk('R', 0, NULL, 0, 1) == OTA_BUSY && !restarts, "no restart while it plays");
    writes = 0;
    CHECK(talk('F', sent(n), m, sent(n), 1460) == OTA_BUSY && !writes, "no update while it plays");
    in_use = false;
    CHECK(talk('R', 0, NULL, 0, 1) == OTA_OK, "the refused update left the old one there");

    have_slot = false;
    writes = 0;
    CHECK(talk('F', sent(n), m, sent(n), 1460) == OTA_NO_SLOT && !writes, "no slot");
    have_slot = true;
    CHECK(talk('F', sent(SLOT + 256), m, 0, 1) == OTA_TOO_BIG && !writes, "too big");
    CHECK(talk('F', sent(n) + 1, m, 0, 1) == OTA_BAD && talk('F', 200, m, 0, 1) == OTA_BAD && !writes, "odd lengths");
    CHECK(talk('F', 0, m, 0, 1) == OTA_BAD && talk('F', 0xFFFFFFFF, m, 0, 1) != OTA_OK && !writes, "silly lengths");
    CHECK(talk('R', 1, m, 1, 1) == DPN_BAD_REQUEST && talk('I', 1, m, 1, 1) == DPN_BAD_REQUEST, "bad requests");
    test_signature();
    test_version();
    CHECK(!early, "first sector written before the rest was right, %d times", early);
    printf("test_ota: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
