/*
 * Copyright (c) 2026 a2picoMb
 *
 * SPDX-License-Identifier: MIT
 */

#include "via6522.h"

uint32_t via6522_read_now;

static void MB_TIME_CRITICAL(via6522_power_up)(via6522_t *via, uint32_t now) {
    via->ora = 0;
    via->orb = 0;
    via->ddra = 0;
    via->ddrb = 0;
    via->acr = 0;
    via->pcr = 0;
    via->ifr = 0;
    via->ier = 0;
    via->sr = 0;
    via->in_a = 0xFF;
    via->in_b = 0xFF;

    // Both counters read $FFFF now and count down from there; nothing armed.
    via->t1_latch = 0xFFFF;
    via->t1_underflowed = true;
    via->t1_run = 0xFFFF;
    via->t1_due = now + 0x10000;

    via->t2_latch = 0xFFFF;
    via->t2_due = now + 0x10000;
    via->t2_armed = 0;
    via6522_t1_arm(via);
}

void via6522_init(via6522_t *via, uint32_t now) {
    via6522_power_up(via, now);
}

void MB_TIME_CRITICAL(via6522_reset)(via6522_t *via, uint32_t now) {
    via6522_power_up(via, now);
}

bool MB_TIME_CRITICAL(via6522_catch_up)(via6522_t *via, uint32_t now) {
    bool flag = false;
    while (via6522_reached(now, via->t1_due)) {
        flag |= via6522_t1_timeout(via);
    }
    if (via6522_t2_due(via, now)) {
        via6522_t2_timeout(via);
        flag = true;
    }
    return flag;
}

void MB_TIME_CRITICAL(via6522_write)(via6522_t *via, uint8_t reg, uint8_t data, uint32_t now) {
    switch (reg & 0x0F) {
    case REG_ORB: // $00
        via->orb = data;
        via->ifr &= ~0x18; // clear bit 4 (CB1), bit 3 (CB2)
        break;

    case REG_ORA: // $01
        via->ora = data;
        via->ifr &= ~0x03; // clear bit 1 (CA1), bit 0 (CA2)
        break;

    case REG_DDRB: // $02
        via->ddrb = data;
        break;

    case REG_DDRA: // $03
        via->ddra = data;
        break;

    case REG_T1CL: // $04
        // 6522 spec: writes to T1C-L only update low-order latch
        via->t1_latch = (via->t1_latch & 0xFF00) | data;
        break;

    case REG_T1CH: // $05
        // 6522 spec: writes to T1C-H write high-order latch, transfer entire latch into counter,
        // clear IFR bit 6, and start Timer 1 counting: it reads N in the next cycle and times out
        // N + 2 cycles after this one (see via6522.h).
        via->t1_latch = (via->t1_latch & 0x00FF) | ((uint16_t)data << 8);
        via->t1_run = via->t1_latch;
        via->t1_due = now + (uint32_t)via->t1_latch + 2;
        via->t1_underflowed = false;
        via->ifr &= ~0x40;
        via6522_t1_arm(via);
        break;

    case REG_T1LL: // $06
        // 6522 spec: writes to T1L-L update low-order latch
        via->t1_latch = (via->t1_latch & 0xFF00) | data;
        break;

    case REG_T1LH: // $07
        // 6522 spec: writes to T1L-H update the high-order latch and clear IFR bit 6. They don't
        // re-arm a one-shot T1 that has fired: only a T1C-H write (loading the counter) does.
        via->t1_latch = (via->t1_latch & 0x00FF) | ((uint16_t)data << 8);
        via->ifr &= ~0x40;
        break;

    case REG_T2CL: // $08
        via->t2_latch = (via->t2_latch & 0xFF00) | data;
        break;

    case REG_T2CH: // $09
        // 6522 spec: writes to T2C-H write high-order latch, transfer entire latch into counter,
        // clear IFR bit 5, and start Timer 2 counting (timing as T1's first run, see via6522.h).
        via->t2_latch = (via->t2_latch & 0x00FF) | ((uint16_t)data << 8);
        via->t2_due = now + (uint32_t)via->t2_latch + 2;
        via->t2_armed = (via->acr & 0x20) ? 0 : 0x20;
        via->ifr &= ~0x20;
        break;

    case REG_SR: // $0A
        via->sr = data;
        via->ifr &= ~0x04; // clear bit 2 (SR)
        break;

    case REG_ACR: // $0B
        via->acr = data;
        if (data & 0x20) {
            via->t2_armed = 0;
        }
        via6522_t1_arm(via);
        break;

    case REG_PCR: // $0C
        via->pcr = data;
        break;

    case REG_IFR: // $0D
        // Write-1-to-clear for bits 0-6 (bit 7 write ignored)
        via->ifr &= ~(data & 0x7F);
        break;

    case REG_IER: // $0E
        // Bit 7 determines set (1) or clear (0) for bits 0-6
        if (data & 0x80) {
            via->ier |= (data & 0x7F);
        } else {
            via->ier &= ~(data & 0x7F);
        }
        break;

    case REG_ORA_NH: // $0F
        via->ora = data;
        // No handshake flags cleared
        break;

    default:
        break;
    }
}
