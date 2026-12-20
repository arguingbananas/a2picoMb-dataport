; dpplayd: the music video with the Apple II doing all the picture work. The card is only storage
; (a byte stream: each read of $C0nE gives the next byte of the uploaded clip, a write to $C0nF rewinds
; it) and the Mockingboard. The 6502 decodes every frame itself (a2pd.py tokens: the bytes that differ
; from frame k-2, which the hidden page holds) straight into the hidden hi-res page, waits for the
; vertical blank on its own floating bus, flips, then makes the frame's AY writes from the track.
; Every frame is shown for exactly 6 + EXTRA fields: decoding takes 0.1 to ~4.5 fields, so the player
; times it with the Mockingboard's own VIA timer 2 (started at each flip) and then waits for the
; number of vertical blanks that makes up the rest. The screen holes get MARK once at the start (the tokens
; never touch them). For the combined firmware with the stream port (a2picoMb USB-DEV-DP).
; Track at TRACK ($6800), as for dpplaymv (mvtrack.py). Parameters (host): $6440/41 frames, $6442 EXTRA.
; Results at $6400: +0/+1 frames played, +4 vsync give-ups, +5 frames shown late (decode too long),
; +6 stopped early: 0 no, 1 a run went past the page, 2 a frame's sync byte was wrong; +7 $A5.
; The guard: if the stream ever got out of step, the tokens would be garbage and could write anywhere. The
; decoder stops instead: a run may not reach the end of the page (the encoder never writes its last byte,
; a screen hole), and each frame must end with $00 and its frame number's low byte.
; Build: cl65 -t none -C mv.cfg --asm-define SLOT=5 -o dpplayd.bin dpplayd.s

.ifndef SLOT
SLOT = 5
.endif
DEVSEL = $C080 + SLOT * 16
STREAM = DEVSEL + $E                ; read: the next byte of the clip
REWIND = DEVSEL + $F                ; write: back to its first byte
HIRES  = $C057                      ; read: the floating bus (and hi-res, already on)
MARK   = $9B
RES    = $6400
NFR    = $6440
EXTRA  = $6442
VIA0   = $C000 + SLOT * $100        ; left AY
VIA1   = VIA0 + $80                 ; right AY
TRACK  = $6800
ptr    = $06
tmp    = $08
lim    = $09                        ; the page after the one being decoded into
trk    = $FA                        ; track pointer
dtmp   = $FC
eh     = $FD                        ; elapsed since the flip, in 256-cycle units (eh:el)
el     = $FE
w1     = $FF
V_T2L  = 8                          ; VIA registers
V_T2H  = 9
V_IFR  = $D
FIELD  = 17030                      ; cycles in a field (65 x 262)
GUARD  = 3                          ; units: closer than this to a field's start counts as past it

start:  jsr ayinit
        lda #<TRACK
        sta trk
        lda #>TRACK
        sta trk + 1
        lda #0
        sta RES
        sta RES + 1
        sta RES + 4
        sta RES + 5
        sta RES + 6
        sta RES + 7
        sta ptr                     ; clear both hi-res pages ($2000-$5FFF)
        lda #$20
        sta ptr + 1
        lda #0
        ldx #$40
        ldy #0
@clr:   sta (ptr), y
        iny
        bne @clr
        inc ptr + 1
        dex
        bne @clr
        lda #$20                    ; MARK in both pages' holes, once
        jsr holes
        lda #$40
        jsr holes
        sta REWIND
        lda $C050                   ; graphics, full screen, page 1, hi-res
        lda $C052
        lda $C054
        lda $C057

frame:  lda RES                     ; even frames into page 2, odd ones into page 1
        lsr a
        lda #$40
        bcc :+
        lda #$20
:       sta ptr + 1
        jsr decode
        bcc :+
        jmp done                    ; the stream is out of step: stop cleanly
:       jsr pace
        lda RES
        lsr a
        bcs @odd
        lda $C055                   ; show page 2, at the start of the blank
        bcc @shown
@odd:   lda $C054                   ; show page 1
@shown: lda #$FE                    ; timer 2 from $FFFE: the time since this flip ($FFFE, not
        sta VIA0 + V_T2L            ; $FFFF: a2picoMb loads latch + 1 into a 16-bit counter, so
        lda #$FF                    ; $FFFF would time out at once; one cycle makes no difference)
        sta VIA0 + V_T2H
        jsr music
        inc RES
        bne :+
        inc RES + 1
:       lda RES
        cmp NFR
        lda RES + 1
        sbc NFR + 1
        bcs done
        jmp frame
done:   jsr aysilence
        lda #0
        sta RES + 2                 ; (no card underruns: the stream is always there)
        sta RES + 3
        lda #$A5
        sta RES + 7
        clc                         ; carry clear: the receiver listens again
        rts

; one frame's tokens from the stream into the page at ptr+1 (ptr = 0)
decode: lda #0
        sta ptr
        tay
        lda ptr + 1
        clc
        adc #$20
        sta lim
@tok:   lda STREAM
        beq @end                    ; $00: end of frame
        bmi @skip                   ; $80-$FF: skip t - $7F
        tax                         ; $01-$7F: that many new bytes
@lit:   lda STREAM
        sta (ptr), y
        iny
        bne :+
        inc ptr + 1
        lda ptr + 1
        cmp lim
        bcs @bad                    ; past the page
:       dex
        bne @lit
        beq @tok
@skip:  and #$7F                    ; Y += (t & $7F) + 1
        sty dtmp
        sec
        adc dtmp
        tay
        bcc @tok
        inc ptr + 1
        lda ptr + 1
        cmp lim
        bcs @bad
        jmp @tok
@end:   lda STREAM                  ; the sync byte: this frame's number, low byte
        cmp RES
        bne @sync
        clc
        rts
@bad:   lda #1
        bne @stop
@sync:  lda #2
@stop:  sta RES + 6
        sec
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

; this frame's AY writes from the track, then step the track pointer past them
music:  ldy #0
        lda (trk), y                ; n
        beq @end
        tax
@pair:  iny
        lda (trk), y                ; chip/reg
        bmi @right
        sta VIA0 + 1                ; left: latch the register
        lda #$07
        sta VIA0
        lda #$04
        sta VIA0
        iny
        lda (trk), y                ; value
        sta VIA0 + 1
        lda #$06
        sta VIA0
        lda #$04
        sta VIA0
        dex
        bne @pair
        beq @end
@right: and #$0F
        sta VIA1 + 1
        lda #$07
        sta VIA1
        lda #$04
        sta VIA1
        iny
        lda (trk), y
        sta VIA1 + 1
        lda #$06
        sta VIA1
        lda #$04
        sta VIA1
        dex
        bne @pair
@end:   iny                         ; 1 + 2n bytes
        tya
        clc
        adc trk
        sta trk
        bcc :+
        inc trk + 1
:       rts

; both VIAs' ports to output, both AYs reset
ayinit: lda #$FF
        sta VIA0 + 3
        sta VIA0 + 2
        sta VIA1 + 3
        sta VIA1 + 2
        lda #$00
        sta VIA0
        sta VIA1
        lda #$04
        sta VIA0
        sta VIA1
        rts

; volumes 0 on both AYs (registers 8-10)
aysilence:
        ldx #8
@v:     txa
        sta VIA0 + 1
        sta VIA1 + 1
        lda #$07
        sta VIA0
        sta VIA1
        lda #$04
        sta VIA0
        sta VIA1
        lda #0
        sta VIA0 + 1
        sta VIA1 + 1
        lda #$06
        sta VIA0
        sta VIA1
        lda #$04
        sta VIA0
        sta VIA1
        inx
        cpx #11
        bne @v
        rts

; wait out the rest of this frame's 6 + EXTRA fields (the flip was at the start of a blank, when
; timer 2 started): count the blanks already passed from the timer, then wait for the others
pace:   jsr elapsed
        ldx #0                      ; X = blanks passed: b_k <= elapsed + GUARD
@cnt:   cpx #7
        beq @got
        lda el
        clc
        adc #GUARD
        sta dtmp
        lda eh
        adc #0
        cmp bhi, x
        bcc @got
        bne @next
        lda dtmp
        cmp blo, x
        bcc @got
@next:  inx
        bne @cnt
@got:   stx dtmp
        txa                         ; within GUARD of blank X: wait until surely past it
        beq @need
@past:  jsr elapsed
        ldx dtmp
        lda eh
        cmp bhi - 1, x
        bcc @past
        bne @need
        lda el
        cmp blo - 1, x
        beq @past
        bcc @past
@need:  lda #6                      ; blanks still to wait for: 6 + EXTRA - passed
        clc
        adc EXTRA
        sec
        sbc dtmp
        beq @late
        bcc @late
        tax
@wait:  jsr vsync
        dex
        bne @wait
        rts
@late:  inc RES + 5                 ; decode overran: show it at the next blank
        jmp vsync

; elapsed = $FFFF - timer 2, in 256-cycle units (high byte only: reading the low byte would clear
; the timer's flag), plus 256 units if the timer has wrapped (its IFR bit 5)
elapsed:
        lda VIA0 + V_IFR
        and #$20
        sta w1
        lda VIA0 + V_T2H
        tax
        lda VIA0 + V_IFR
        and #$20                    ; a wrap between the reads: trust the flag read after if the
        cpx #$80                    ; high byte is from after the wrap ($FF..), else the one before
        bcs :+
        lda w1
:       cmp #$20
        lda #0
        rol a                       ; eh = wrapped
        sta eh
        txa
        eor #$FF
        sta el
        rts

; the start of blank k (k = 1..7) after the flip, in 256-cycle units: floor(k * FIELD / 256)
blo:    .byte <(1*FIELD/256), <(2*FIELD/256), <(3*FIELD/256), <(4*FIELD/256), <(5*FIELD/256), <(6*FIELD/256), <(7*FIELD/256)
bhi:    .byte >(1*FIELD/256), >(2*FIELD/256), >(3*FIELD/256), >(4*FIELD/256), >(5*FIELD/256), >(6*FIELD/256), >(7*FIELD/256)
