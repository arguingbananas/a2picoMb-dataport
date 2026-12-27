/*
 * Copyright (c) 2026 a2picoMb-dataport
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef _OTA_H
#define _OTA_H

#include <stdbool.h>
#include <stdint.h>

// Two firmware slots with rollback (build option A2PICOMB_OTA, experiment). The flash holds a
// partition table (partitions.json) and two slots, A and B; the boot ROM puts a new firmware in the
// slot not in use and starts it on trial. It has to keep itself (rom_explicit_buy) within 16.7 s of
// its start, or the boot ROM goes back to the one before. One that came over Wi-Fi keeps itself only
// when it is on the network again: otherwise it could never be replaced that way.

void ota_task(void);                // Core 0, every time round the main loop
const char *ota_line(void);         // which firmware runs, for the USB serial port
uint32_t ota_version(void);         // major << 16 | minor
uint32_t ota_state(void);           // slot (0 A, 1 B, 0xFF none) | state << 8 (1 kept, 2 on trial, 3 not kept)
void ota_restart(void);             // into the firmware just checked, in a second's time

#endif /* _OTA_H */
