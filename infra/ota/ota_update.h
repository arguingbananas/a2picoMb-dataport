/*
 * Copyright (c) 2026 a2picoMb-dataport
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef _OTA_UPDATE_H
#define _OTA_UPDATE_H

#include <stdbool.h>
#include <stdint.h>

// A new firmware into the slot not in use (Core 0). What comes in:
//   the first piece's SHA-256, and a signature (Ed25519) of
//     OTA_SIGNED + the image's length, 4 bytes, low first + that SHA-256;
//   the image in pieces of a sector (the last may be shorter: whole 256-byte pages), each but the last
//     followed by the SHA-256 of the next piece, which includes the one that follows that.
// So each piece is known to be signed before it is written. The first sector is written last: without it
// the boot ROM finds nothing there, so an update that breaks off can't be started. Its version (in the
// first sector) must be higher than that of the firmware that runs: otherwise anyone who has an older signed
// one could bring its faults back. An older one goes on by USB, or is built again with a higher version.
// No Pico code here, so tests/host/test_ota.c runs it on a computer; ota.c has the hardware's side.

#define OTA_SECTOR 4096u
#define OTA_DIGEST 32u
#define OTA_HEAD (OTA_DIGEST + 64u)      // the first SHA-256 and the signature
#define OTA_SIGNED "a2picoMb-dataport firmware 1\n"

enum { OTA_OK, OTA_BUSY = 5, OTA_BAD, OTA_NO_SLOT, OTA_TOO_BIG, OTA_UNSIGNED, OTA_TOO_OFTEN, OTA_OLD, OTA_MORE = 0xFF };
                                                            // (with DPN_* in dp_net.h)

uint32_t ota_begin(uint32_t length);                        // OTA_OK, or why not
uint32_t ota_data(const uint8_t *data, uint32_t len);       // returns how many bytes it took: 0, ota_work() first
uint32_t ota_work(void);                                    // check and write what is in. OTA_MORE: go on. 2 KB of stack
void ota_cancel(void);
bool ota_ready(void);                                       // a checked firmware is there to be started

// Free while the firmware that runs is on trial (no update can begin then)
extern uint8_t ota_buffer[OTA_SECTOR];

// The hardware's side
bool ota_slot(uint32_t *size);                              // the slot not in use; false: the card has none
bool ota_may_write(void);                                   // false: too many updates lately (the flash wears)
bool ota_in_use(void);                                      // the Apple II is playing something
void ota_flash_write(uint32_t offset, const uint8_t *sector);   // erase and write one; NULL: only erase
const uint8_t *ota_flash_read(uint32_t offset);
const uint8_t *ota_key(void);                               // the public key, 32 bytes (build option A2PICOMB_OTA_KEY)

typedef struct {
    uint32_t h[8], length;
    uint8_t block[64];
} sha256_t;
void sha256_start(sha256_t *s);
void sha256_add(sha256_t *s, const uint8_t *data, uint32_t len);
void sha256_end(sha256_t *s, uint8_t out[OTA_DIGEST]);

#endif /* _OTA_UPDATE_H */
