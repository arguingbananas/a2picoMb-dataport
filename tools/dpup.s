; dpup: relay an a2pc clip upload to the data port card.
; Run through the a2kit receiver (JSR $1000, returns with carry clear). The host sends each chunk
; of the clip to $2000 with the receiver's own checked packets, then runs this to pass it on.
; Parameters (host, at $11E0): MODE 1 begin, 2 data (LEN bytes from $2000), 3 commit (and wait
; for the card's check), 0 status only; LEN low/high.
; Results at $11F0: +0 card status (0 none, 1 receiving, 2 checking, 3 OK, 4 bad, 5 too big),
; +1..+3 bytes the card has received, +4/+5 frames in the clip, +7 $A5 when done.
; Build: cl65 -t none -C dpup.cfg --asm-define SLOT=5 -o dpup.bin dpup.s

.ifndef SLOT
SLOT = 5
.endif
DEVSEL = $C080 + SLOT * 16
UPBYTE = DEVSEL + 8
UPCMD  = DEVSEL + 9
UPSTAT = DEVSEL + 10
MODE   = $11E0
LENLO  = $11E1
LENHI  = $11E2
RES    = $11F0
CHUNK  = $2000
ptr    = $06
tmp    = $08

start:  lda #0
        sta RES + 7
        lda MODE
        cmp #1
        beq begin
        cmp #2
        beq data
        cmp #3
        beq commit
        jmp report

begin:  lda #1
        sta UPCMD
        jmp report

data:   lda #<CHUNK
        sta ptr
        lda #>CHUNK
        sta ptr + 1
        ldy #0
        ldx LENHI                   ; whole pages first
        beq part
full:   lda (ptr), y
        sta UPBYTE
        iny
        bne full
        inc ptr + 1
        dex
        bne full
part:   ldy #0
        cpy LENLO
        beq report
@p:     lda (ptr), y
        sta UPBYTE
        iny
        cpy LENLO
        bne @p
        jmp report

commit: lda #2
        sta UPCMD
        lda #0                      ; wait while the card checks (status 2), at most ~0.85 s
        sta tmp
        ldx #0
@w:     lda UPSTAT
        cmp #2
        bne report
        dex
        bne @w
        dec tmp
        bne @w

report: lda UPSTAT
        sta RES
        lda DEVSEL + $B             ; (latches the 24-bit count)
        sta RES + 1
        lda DEVSEL + $C
        sta RES + 2
        lda DEVSEL + $D
        sta RES + 3
        lda DEVSEL + 3
        sta RES + 4
        lda DEVSEL + 4
        sta RES + 5
        lda #$A5
        sta RES + 7
        clc                         ; carry clear: the receiver listens again
        rts
