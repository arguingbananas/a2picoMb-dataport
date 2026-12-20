; dpplay2: play a whole clip from the data port card, tear-free, flipping only at the start
; of the vertical blank. Run through the a2kit receiver (JSR $6000,
; returns with carry clear).
; Like dpplay, it copies each frame (eight 1 KB blocks from the card) into the hidden hi-res page,
; but then puts MARK ($9B) back into that page's screen holes (the copy brings the clip's zeros)
; and waits for the vertical blank before flipping, the way a2kit's video player does on a II+
; (runtime/video.s, vsync): the floating bus shows hole bytes only in the top third of the screen
; and the blank, so after ~6 lines without MARK the next MARK is the start of the blank. Copy +
; holes take ~5.3 fields, so every frame is shown for exactly 6 fields (10 fps); EXTRA more
; fields per frame slow it down. No visible byte of the clip may be $9B (none is).
; Parameters (host): $6440/41 frames to play, $6442 EXTRA fields per frame.
; Results at $6400: +0/+1 frames played, +2/+3 card underruns, +4 vsync give-ups,
; +6 3 if the card had no clip to show (nothing played), else 0; +7 $A5.
; Build: cl65 -t none -C dpplay.cfg --asm-define SLOT=5 -o dpplay2.bin dpplay2.s

.ifndef SLOT
SLOT = 5
.endif
DEVSEL = $C080 + SLOT * 16          ; $C0n0 next block, $C0n1 restart, $C0n2 ready, $C0n5/6 underruns
SLOTPG = $C000 + SLOT * $100
HIRES  = $C057                      ; read: the floating bus (and hi-res, already on)
MARK   = $9B
RES    = $6400
NFR    = $6440
EXTRA  = $6442
ptr    = $06
tmp    = $08

.macro COPY1K dst
.scope
        ldx #0
loop:
.repeat 4, p
        lda $C800 + p * $100, x
        sta dst + p * $100, x
.endrepeat
        inx
        bne loop
        sta DEVSEL                  ; next block
.endscope
.endmacro

start:  lda #0
        sta RES
        sta RES + 1
        sta RES + 4
        sta RES + 6
        sta RES + 7
        lda #$20                    ; MARK in both pages' holes before the first wait
        jsr holes
        lda #$40
        jsr holes
        lda $CFFF                   ; release every card's $C800 window
        lda SLOTPG + $10            ; claim it for this card ($Cn10: not a Mockingboard register)
        sta DEVSEL + 1              ; restart the clip
        ldx #0                      ; until the card has block 0 ready (milliseconds), or 0.7 s:
        ldy #0                      ; with no clip, or one for dpplayd, it never is
wait:   lda DEVSEL + 2
        bne ready
        inx
        bne wait
        iny
        bne wait
        lda #3
        sta RES + 6
        jmp done
ready:  lda $C050                   ; graphics, full screen, page 1, hi-res
        lda $C052
        lda $C054
        lda $C057

frame:  lda RES                     ; even frames into page 2, odd ones into page 1
        lsr a
        bcc even
        jmp odd                     ; (the copy code is too long for a branch)
even:
.repeat 8, q
        COPY1K $4000 + q * $400
.endrepeat
        lda #$40
        jsr holes
        jsr fields
        lda $C055                   ; show page 2, at the start of the blank
        jmp shown
odd:
.repeat 8, q
        COPY1K $2000 + q * $400
.endrepeat
        lda #$20
        jsr holes
        jsr fields
        lda $C054                   ; show page 1, at the start of the blank
shown:  inc RES
        bne :+
        inc RES + 1
:       lda RES
        cmp NFR
        lda RES + 1
        sbc NFR + 1
        bcs done
        jmp frame
done:   lda DEVSEL + 5              ; the card's underrun count
        sta RES + 2
        lda DEVSEL + 6
        sta RES + 3
        lda $CFFF                   ; release the window
        lda #$A5
        sta RES + 7
        clc                         ; carry clear: the receiver listens again
        rts

; MARK into the 512 screen-hole bytes ($xx78-$xx7F, $xxF8-$xxFF) of the page at A * 256
holes:  sta ptr + 1
        lda #0
        sta ptr
        ldx #32
@page:  lda #MARK
        ldy #$78
@h1:    sta (ptr), y
        iny
        cpy #$80
        bne @h1
        ldy #$F8
@h2:    sta (ptr), y
        iny
        bne @h2
        inc ptr + 1
        dex
        bne @page
        rts

; wait for the start of the blank, then EXTRA more blanks
fields: jsr vsync
        ldx EXTRA
        beq @done
@more:  jsr vsync
        dex
        bne @more
@done:  rts

; wait for the start of the vertical blank (from a2kit runtime/video.s): ~6 lines with no MARK,
; then the first MARK. Gives up (counted in RES+4) rather than hang without a floating bus.
vsync:  lda #200
        sta tmp
@quiet: ldy #20                     ; 20 x 21 cycles with no MARK, 2 reads each
@q:     lda HIRES
        cmp #MARK
        beq @again
        lda HIRES
        cmp #MARK
        beq @again
        dey
        bne @q
        lda #2                      ; then the first MARK (3 reads every 29 cycles)
        sta tmp
@w:     lda HIRES
        cmp #MARK
        beq @done
        lda HIRES
        cmp #MARK
        beq @done
        lda HIRES
        cmp #MARK
        beq @done
        dey
        bne @w
        dec tmp
        bne @w
        inc RES + 4                 ; no MARK found: flip anyway
@done:  rts
@again: dec tmp
        bne @quiet
        inc RES + 4
        rts
