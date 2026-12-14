; phi0test: is the card's hardware PHI0 cycle counter exact? Loaded at $6000 and run by the a2kit
; receiver (JSR); returns with CLC/RTS.
;
; The counter (infra/phi0) is read at $Cn90-$Cn93, test registers built with A2PICOMB_PHI0_TESTREGS: the first read
; latches the count and returns its low byte, the next three return the other bytes. This reads it
; before and after a loop of known length, five times, with the loop run m = 1, 2, 4, 16 and 64
; times. One pass of the loop is exactly 1286 cycles (ldx 2 + 256 * dex/bne 1279 + dey 2 + bne 3),
; so the difference between two measurements must be 1286 * (m2 - m1) cycles, with no error.
; Results at $6200: five measurements of 8 bytes (count before, count after; little endian).
; Build: make -C tests/hardware SLOT=5 phi0test.bin

.ifndef SLOT
SLOT = 5
.endif
CNT = $C000 + SLOT * $100 + $90
RES = $6200

.macro MEAS m, slot
        .local outer, inner
        lda CNT                     ; latches the count
        sta RES + slot * 8 + 0
        lda CNT + 1
        sta RES + slot * 8 + 1
        lda CNT + 2
        sta RES + slot * 8 + 2
        lda CNT + 3
        sta RES + slot * 8 + 3
        ldy #m
outer:  ldx #0
inner:  dex
        bne inner
        dey
        bne outer
        lda CNT
        sta RES + slot * 8 + 4
        lda CNT + 1
        sta RES + slot * 8 + 5
        lda CNT + 2
        sta RES + slot * 8 + 6
        lda CNT + 3
        sta RES + slot * 8 + 7
.endmacro

        php
        sei
        MEAS 1, 0
        MEAS 2, 1
        MEAS 4, 2
        MEAS 16, 3
        MEAS 64, 4
        plp
        clc                         ; carry set would send the receiver to the Monitor
        rts
