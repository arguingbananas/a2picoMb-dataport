; dpwindow: does the $C800 window show the clip's blocks, and does the card let go of $C800? Loaded at
; $6000 and run by the a2kit receiver (JSR); returns with CLC/RTS. Checked by dpwindow_check.py.
;
; The card must hold a version 1 clip (dpload.py). This program:
;   1. writes the delay at $5F00 to $Cn94 (test builds with A2PICOMB_DMA_WINDOW and
;      A2PICOMB_PHI0_TESTREGS hold each DMA window read back by that many PIO clocks; other builds
;      ignore the write);
;   2. releases every card's window ($CFFF), claims it for this card ($Cn10), rewinds the clip
;      ($C0n1) and waits for block 0;
;   3. steps over SKIP blocks ($5F02; the clip may start with blank frames, where every block looks
;      the same), about 20 ms apart so each next block is decoded by the time it moves on; then
;      copies NB blocks ($5F01) of the window to $2000, $2400, ..., moving on with $C0n0 and waiting
;      for each block, so it checks the window right after a rewind and after each move. It also reads
;      one byte of the new block in the instruction straight after each $C0n0 (offset low at
;      $5F10 + b, high at $5F28 + b, chosen by the check so the old block's byte differs; patched into
;      the read so it is a plain absolute read), the earliest the 6502 can, to
;      show Core 1 sends the new base in time; the card only moves to a block that's decoded already;
;   4. releases the window and claims it again, reading a byte (offset at $5F18/$5F30) straight after
;      the claim;
;   5. releases the window, selects the Super Serial Card in slot 2 ($C200), which then puts its ROM
;      at $C800, reads $C800 straight away, copies $C800-$CBFF to $4000, and releases that too. With
;      the card still answering, two cards would drive the bus and the copy wouldn't match the ROM.
; Results at $5000: [0] 0 = done, 1 = a block never became ready; [1]/[2] underruns ($C0n5) after the
; claim and at the end (equal: every move happened); [7] $A5 when finished;
; $5010 + b: the byte read straight after moving to block b (b = 1 ... NB - 1); $5018: straight after
; the claim; $5019: $C800 straight after selecting the SSC.
; Build: make -C tests/hardware SLOT=5 dpwindow.bin

.ifndef SLOT
SLOT = 5
.endif
DEVSEL = $C080 + SLOT * 16
SLOTPG = $C000 + SLOT * $100
SSCPG  = $C200                      ; the Super Serial Card, slot 2
RES    = $5000
DELAY  = $5F00
NB     = $5F01
SKIP   = $5F02
SKIPN  = $5F21                      ; blocks still to step over
OFFLO  = $5F10                      ; offsets for the reads straight after a move (+ b) or the claim (+ 8)
OFFHI  = $5F28
BIDX   = $5F20                      ; the block being copied
FIRST  = $5010
SRC    = $06                        ; zero page $06-$09: free in the Apple II monitor
DST    = $08

start:  lda #0
        sta RES
        sta RES + 7
        lda DELAY
        sta SLOTPG + $94
        lda $CFFF                   ; release every card's window
        lda SLOTPG + $10            ; claim it for this card
        sta DEVSEL + 1              ; rewind to block 0
        lda DEVSEL + 5
        sta RES + 1
        lda SKIP
        sta SKIPN
        beq go
skip:   jsr ready
        bcs fail
        jsr pause
        sta DEVSEL + 0              ; next block
        dec SKIPN
        bne skip
go:     lda #$20
        sta DST + 1
        ldx NB
        lda #0
        sta BIDX
block:  jsr ready
        bcs fail
        jsr copy
        dex
        beq last
        inc BIDX
        ldy BIDX
        lda OFFLO, y
        sta rd1 + 1
        lda OFFHI, y
        ora #$C8
        sta rd1 + 2
        sta DEVSEL + 0              ; next block
rd1:    lda $C800                   ; straight away (patched): the new base must be in already
        sta FIRST, y
        jmp block
last:   lda DEVSEL + 5
        sta RES + 2
        lda OFFLO + 8
        sta rd2 + 1
        lda OFFHI + 8
        ora #$C8
        sta rd2 + 2
        lda $CFFF                   ; release ours
        lda SLOTPG + $10            ; claim it again
rd2:    lda $C800                   ; straight away (patched)
        sta FIRST + 8
        lda $CFFF                   ; release ours
        lda SSCPG                   ; the SSC takes $C800
        lda $C800                   ; straight away: the SSC's byte, not ours
        sta FIRST + 9
        lda #$40
        sta DST + 1
        jsr copy
        lda $CFFF                   ; release the SSC's
        jmp done
fail:   lda #1
        sta RES
done:   lda #$A5
        sta RES + 7
        clc
        rts

; Wait for $C0n2 = 1, about 0.5 s at most. Carry set if it never came.
ready:  ldy #0
        lda #0
        sta SRC + 1
@poll:  lda DEVSEL + 2
        cmp #1
        beq @ok
        dey
        bne @poll
        dec SRC + 1
        bne @poll
        sec
        rts
@ok:    clc
        rts

; About 20 ms (16 x 256 x 5 cycles).
pause:  ldx #16
@out:   ldy #0
@in:    dey
        bne @in
        dex
        bne @out
        rts

; Copy $C800-$CBFF to (DST); DST + 1 moves on 4 pages.
copy:   lda #0
        sta SRC
        sta DST
        lda #$C8
        sta SRC + 1
@page:  ldy #0
@byte:  lda (SRC), y                ; no page crossing: no extra read
        sta (DST), y
        iny
        bne @byte
        inc DST + 1
        inc SRC + 1
        lda SRC + 1
        cmp #$CC
        bne @page
        rts
