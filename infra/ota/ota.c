/*
 * Copyright (c) 2026 a2picoMb-dataport
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>

#include <a2pico.h>
#include <boot/picobin.h>
#include <boot/picoboot_constants.h>
#include <hardware/flash.h>
#include <hardware/structs/io_bank0.h>
#include <hardware/structs/powman.h>
#include <hardware/structs/watchdog.h>
#include <hardware/sync.h>
#include <pico/bootrom.h>
#include <pico/stdlib.h>

#include "dataport.h"
#include "mb_core.h"
#include "ota.h"
#include "ota_key.h"
#include "ota_update.h"
#include "wifi.h"

#define GPIO_RESET 27              // the slot's /RESET (a2pico2.pio), which Core 1 has an interrupt on
#define KEEP_MS 5000u               // the main loop has gone round this long: good enough to keep
#define TRIAL_MS 60000u              // and this long at most, to get back on the network
#define QUIET_MS 3000u              // the Apple II has left the card alone this long: free for an update
#define UPDATES 8                   // so many at once, and then one every UPDATE_MS: a signed firmware can be
#define UPDATE_MS 600000u           // sent again by anyone who has it, and a sector lasts 100,000 erases
#define SCRATCH 6                   // POWMAN SCRATCH6, kept over every restart but a power-on:
#define SCRATCH_TAG 0x0A60u         // this + the updates still allowed, or restarts would make that limit useless
#define BY_NETWORK 0x10u            // + this for one restart, into a firmware that came over the network

static enum { UNKNOWN, KEPT, TRIAL, FAILED } state;
static int slot = -1, error;
static bool by_network;
static uint32_t updates_left = UPDATES, updates_since;
static uint32_t other_base, other_size;     // the slot not in use: where in the flash
static uint32_t touched_ms, restart_ms;
static bool restarting;

static void keep_count(uint32_t mark) {
    powman_hw->scratch[SCRATCH] = POWMAN_PASSWORD_BITS | SCRATCH_TAG | mark | updates_left;
}

static void find_slots(void) {
    boot_info_t info;
    state = KEPT;
    uint32_t kept = powman_hw->scratch[SCRATCH] & 0xFFFFu;
    if ((kept & 0xFFE0u) == SCRATCH_TAG) {
        by_network = kept & BY_NETWORK;
        updates_left = kept & 0xF;
    }
    keep_count(0);                  // not for the one before, if the boot ROM goes back to it
    if (!rom_get_boot_info(&info)) {
        return;
    }
    if (info.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING) {
        state = TRIAL;              // (on a card without slots too)
    }
    if (info.partition < 0 || info.partition > 1) {
        return;
    }
    slot = info.partition;
    uint32_t where[4];              // what is in it, location, flags
    int n = rom_get_partition_table_info(where, count_of(where), PT_INFO_PARTITION_LOCATION_AND_FLAGS |
                                         PT_INFO_SINGLE_PARTITION | (uint32_t)(1 - slot) << 24);
    if (n >= 3) {
        uint32_t from = (where[1] & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
        uint32_t to = (where[1] & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB;
        other_base = from * FLASH_SECTOR_SIZE;
        other_size = (to + 1 - from) * FLASH_SECTOR_SIZE;
    }
}

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

// Anything the Apple II does with the card that an update would spoil
static void watch_apple(void) {
    static uint32_t last;
    uint32_t sum = mb_core_get_audio_event_count(0) + 3 * mb_core_get_audio_event_count(1) + 5 * dp_rd +
                   7 * dp_ring_ack + 17 * dp_up_len + 11 * *(volatile uint32_t *)&dp_spos + 13 * dp_up_gen;
    if (sum != last || mb_core_ssi263_is_active()) {
        last = sum;
        touched_ms = now_ms();
    }
}

// Core 1's /RESET handler starts in flash. While that can't be read, a Ctrl-Reset waits: its edges stay latched.
#define RESET_FALL (GPIO_IRQ_EDGE_FALL << 4 * (GPIO_RESET % 8))
static io_rw_32 *reset_irq(void) { return &io_bank0_hw->proc1_irq_ctrl.inte[GPIO_RESET / 8]; }

static uint32_t reset_irq_off(void) {
    uint32_t edges = *reset_irq();
    *reset_irq() = 0;
    busy_wait_us(1000);             // Core 1 may just have entered it: it takes far less than this
    return edges;
}

// The falling edge first, until Core 1 has dealt with it. Given both at once (a short reset), a2pico's
// handler only stops the bus, and doesn't start it again.
static void reset_irq_back(uint32_t edges) {
    *reset_irq() = edges & ~(GPIO_IRQ_EDGE_RISE << 4 * (GPIO_RESET % 8));
    for (uint32_t start = time_us_32(); (io_bank0_hw->intr[GPIO_RESET / 8] & RESET_FALL & edges) && time_us_32() - start < 1000; ) {
        tight_loop_contents();
    }
    *reset_irq() = edges;
}

void ota_task(void) {
    if (state == UNKNOWN) {
        find_slots();
    }
    watch_apple();
#if !A2PICOMB_OTA_TEST_BAD          // a firmware that never keeps itself, to see the boot ROM go back
    if (state == TRIAL && now_ms() >= KEEP_MS
        && (!by_network || wifi_joined())) {
        watchdog_hw->load = 0xFFFFFF;
        // Core 1 may go on (PICO_FLASH_ASSUME_CORE1_SAFE): all it runs is in RAM but for that handler
        uint32_t edges = reset_irq_off();
        error = rom_explicit_buy(ota_buffer, sizeof ota_buffer);
        reset_irq_back(edges);
        state = error ? FAILED : KEPT;
    }
    // The boot ROM's trial is a watchdog of 16.7 s. A main loop that goes round may have longer, up to
    // TRIAL_MS; one that stops goes back as always.
    if (state == TRIAL && now_ms() < TRIAL_MS - 16000) {
        watchdog_hw->load = 0xFFFFFF;
    }
#endif
    if (restarting && now_ms() - restart_ms > 500) {    // the computer has had its answer by now
        if (wifi_joined()) {
            wifi_stop();
        }
    }
}

uint32_t ota_version(void) { return PICO_CRT0_VERSION_MAJOR << 16 | PICO_CRT0_VERSION_MINOR; }

uint32_t ota_state(void) { return (uint32_t)(slot & 0xFF) | (uint32_t)state << 8; }

const char *ota_line(void) {
    static const char *const names[] = { "starting", "kept", "on trial", "NOT KEPT" };
    static char line[120];
#ifdef A2PICO_PROBE                 // what a2pico measured to tell whether the board has the radio
    extern volatile uint16_t a2_probe[4];
    snprintf(line, sizeof line, "[OTA] slot %c version %d.%d %s err=%d radio=%d probe=%u,%u,%u,%u\r\n",
             slot < 0 ? '-' : 'A' + slot, PICO_CRT0_VERSION_MAJOR, PICO_CRT0_VERSION_MINOR, names[state], error,
             a2pico_radio(), a2_probe[0], a2_probe[1], a2_probe[2], a2_probe[3]);
#else
    snprintf(line, sizeof line, "[OTA] slot %c version %d.%d %s err=%d\r\n", slot < 0 ? '-' : 'A' + slot,
             PICO_CRT0_VERSION_MAJOR, PICO_CRT0_VERSION_MINOR, names[state], error);
#endif
    return line;
}

// ---- for ota_update.c ----

const uint8_t *ota_key(void) {
    static const uint8_t key[32] = OTA_KEY;
    return key;
}

bool ota_slot(uint32_t *size) {
    *size = other_size;
    // (on trial, the other slot is the one to go back to; before a restart, the one to be started)
    return state == KEPT && !restarting && other_size != 0;
}

bool ota_in_use(void) { return now_ms() - touched_ms < QUIET_MS; }

bool ota_may_write(void) {
    uint32_t more = (now_ms() - updates_since) / UPDATE_MS;
    updates_since += more * UPDATE_MS;
    updates_left = updates_left + more > UPDATES ? UPDATES : updates_left + more;
    if (updates_left == 0) {
        return false;
    }
    updates_left--;
    keep_count(0);
    return true;
}

// Up to 50 ms or so with Core 0's interrupts off. Core 1 goes on serving the bus from RAM.
void ota_flash_write(uint32_t offset, const uint8_t *sector) {
    if (offset >= other_size) {
        return;
    }
    uint32_t irq = save_and_disable_interrupts(), edges = reset_irq_off();
    flash_range_erase(other_base + offset, FLASH_SECTOR_SIZE);
    if (sector) {
        flash_range_program(other_base + offset, sector, FLASH_SECTOR_SIZE);
    }
    reset_irq_back(edges);
    restore_interrupts(irq);
}

const uint8_t *ota_flash_read(uint32_t offset) {
    return (const uint8_t *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + other_base + offset);
}

void ota_restart(void) {
    if (restarting) {
        return;                     // asked again: it doesn't put it off
    }
    keep_count(BY_NETWORK);
    restarting = true;
    restart_ms = now_ms();
    rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE, 1000, XIP_BASE + other_base, 0);
}
