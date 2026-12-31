/*
 * Writing the card's flash while Core 1 goes on serving the bus (Wi-Fi builds).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef CARD_FLASH_H
#define CARD_FLASH_H

#include <stdint.h>

// Core 1 runs from RAM, but for its /RESET interrupt, which starts in flash. While the flash can't be
// read, hold that back: a Ctrl-Reset waits (its edges stay latched) and is dealt with on release.
uint32_t card_flash_hold_reset(void);           // returns what card_flash_release_reset() needs
void card_flash_release_reset(uint32_t edges);

// Erases the sector at 'offset' and programs 'len' bytes there (whole pages; none if data is NULL).
// About 50 ms with Core 0's interrupts off: a gap in the sound. Core 0 only.
void card_flash_write(uint32_t offset, const uint8_t *data, uint32_t len);

#endif
