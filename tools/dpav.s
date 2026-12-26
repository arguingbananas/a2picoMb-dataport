; dpav: live hi-res pictures with sound, over Wi-Fi. A computer streams both in one (dpavlib.py lays it out)
; and this copies each picture from $C0nE into the hidden page while it plays the sound on the
; Mockingboard: two volume levels a sample, on channels A and B of its first AY (tones and noise off, so the
; volume is the output). What is heard is their sum; one AY adds them up itself, so it takes one speaker.
; There is no clock: a COPY pass takes PERIOD cycles, the others up to 6 less or 5 more, so that a
; picture takes exactly 8 fields of 17,030 cycles (7.49 a second). The first one is lined up with the
; vertical blank, so every page change falls into it and nothing tears. (On a 50 Hz machine it does.)
; tools/sim_dpav.py checks all that. A pass: 3 bytes of sound, then
;   COPY pass   10 bytes of picture; twelve of them make 120, half a page less the bytes never shown
;   ROW pass    after those twelve: on to the next half page
;   SHOW pass   after 64 times that: show the picture, look at the keyboard and at what has come in
; so a picture is PASSES = 64 * 13 + 1 passes, and BYTES = 10179 of the stream.
; A picture only begins when all of it has come in; until then the sound stands still.
; The bytes of the screen that are never shown hold MARK, to see the blank by (as in dpplay2.s): no
; byte of a picture may be MARK (dpavlib.py sees to that).
; Start it before or after the computer begins; any key stops it.
; Results at $6400, as dplive's: +0/+1 pictures shown, +2 how it ended (0 the stream ended, 1 it was broken
; off, 2 a key), +3/+4 times it had to wait for the network, once running, +5 times it didn't find the
; blank; +7 $A5 when done.
; Build: make -C tools SLOT=5

.ifndef SLOT
SLOT = 5
.endif
DEVSEL = $C080 + SLOT * 16
PAGES  = DEVSEL + $7
STATE  = DEVSEL + $A
STREAM = DEVSEL + $E
AY     = $C000 + SLOT * 256         ; the first AY's VIA: port B +0, port A +1, directions +2 and +3
AY2    = AY + $80                   ; the other one only gets a reset
KBD    = $C000
STROBE = $C010
RES    = $6400
PERIOD = 164
PASSES = 64 * 13 + 1
MARK   = $9B
HIRES  = $C057                      ; read: the floating bus (and hi-res, already on)
BYTES  = PASSES * 3 + 7680
NEED   = (BYTES + 255) / 256        ; pages that hold a picture
FIRST  = 4 * NEED                   ; as many before it starts: 0.5 s against a network that falters
half   = $06                        ; the half page: 0 or $80
limit  = $07                        ; where in the page it ends
dst    = $08                        ; high byte of the page being filled
begun  = $09                        ; $FF once it has started
need   = $0A
showx  = $0B                        ; the page to show: 0 page 1, 1 page 2
ptr    = $0C
tmp    = $0E

; Y holds 4. The first level goes to the channel that is still selected, then the other one is selected and
; gets the second, 36 cycles later; so the two channels take turns to be first.
.macro SOUND                        ; 54 cycles
        lda STREAM
        sta AY + 1
        lda #6                      ; write
        sta AY
        sty AY
        lda STREAM                  ; the other channel's volume register
        sta AY + 1
        lda #7                      ; select
        sta AY
        sty AY
        lda STREAM
        sta AY + 1
        lda #6
        sta AY
        sty AY
.endmacro

.macro IDLE n                       ; n cycles, 2 or more; changes nothing
        .if (n) .mod 2
        bit half
        .repeat ((n) - 3) / 2
        nop
        .endrepeat
        .else
        .repeat (n) / 2
        nop
        .endrepeat
        .endif
.endmacro

start:  lda #0
        ldx #7
@clr:   sta RES, x
        dex
        bpl @clr
        sta begun
        lda #FIRST
        sta need
        lda #$FF                    ; both AYs: ports out, reset
        sta AY + 3
        sta AY2 + 3
        lda #7
        sta AY + 2
        sta AY2 + 2
        jsr quiet
        jsr clear
        lda #7                      ; tones and noise off
        ldx #$3F
        jsr ayset
        lda #8                      ; channel A's volume: the first sample is written to it
        jsr latch
        sta $C050                   ; graphics, full screen, page 1, hi-res
        sta $C052
        sta $C054
        sta $C057
        lda #$40                    ; the first picture goes into page 2
        sta dst
        jsr patch
        lda #0
        sta half
        lda #120
        sta limit
        jmp slow

; ---- COPY ---- 54 + 10 * 9 + 20 = 164
copy:   SOUND
        .repeat 10, i
        lda STREAM
        .ident(.sprintf("st%d", i)): sta $4000 + i, x
        .endrepeat
        txa
        adc #10                     ; (carry clear: cpx, X below the limit)
        tax
        IDLE 8
        cpx limit
        bne copy

; ---- ROW ---- 54 + 104 or so, less the cycle the branch above didn't take
        SOUND
        lda half                    ; 3
        eor #$80                    ; 2
        sta half                    ; 3
        tax                         ; 2
        beq @next                   ; 2 / 3
        lda #120 + $80              ; 2
        sta limit                   ; 3
        clc                         ; 2  = 19
        IDLE 104 - 19 - 3
        jmp copy                    ; 3
@next:  lda #120                    ; 2
        sta limit                   ; 3
        inc dst                     ; 5
        lda dst                     ; 3
        tay                         ; 2
        and #$1F                    ; 2
        beq @last                   ; 2 / 3
        tya                         ; 2
        jsr patch                   ; 52
        ldy #4                      ; 2
        clc                         ; 2
        IDLE 106 - 91 - 3           ; (3 of them: branches that cross a page)
        jmp copy                    ; 3
@last:  lda #0                      ; 2     $60: page 2 is full, $40: page 1
        cpy #$60                    ; 2
        rol a                       ; 2
        sta showx                   ; 3
        tax                         ; 2
        lda other, x                ; 4
        sta dst                     ; 3
        jsr patch                   ; 52
        ldy #4                      ; 2
        IDLE 113 - 106

; ---- SHOW ---- 54 + 115
        SOUND
        ldx showx                   ; 3
        sta $C054, x                ; 5
        inc RES                     ; 6
        bne @c                      ; 3 / 2     (5 cycles more every 256 pictures)
        inc RES + 1
@c:     bit KBD                     ; 4
        bmi key                     ; 2
        ldx PAGES                   ; 4
        cpx #NEED                   ; 2
        bcc slow                    ; 2
        ldx #0                      ; 2
        clc                         ; 2
        IDLE 115 - 35 - 3
        jmp copy                    ; 3
other:  .byte $40, $20

slow:   jsr wait
        bcs stop
        jsr vsync                   ; the start of the blank
        ldy #2                      ; 2,300 cycles on, so that the pages change in the middle of it
        ldx #234
@d:     dex
        bne @d
        ldx #234
        dey
        bne @d
        ldx #0
        ldy #4
        clc
        jmp copy

key:    sta STROBE
        lda #2
stop:   sta RES + 2
        jsr quiet
        sta $C051                   ; text, page 1
        sta $C054
        lda #$A5
        sta RES + 7
        clc                         ; carry set would send the receiver to the Monitor
        rts

patch:  .repeat 10, i               ; 52 with the jsr
        sta .ident(.sprintf("st%d", i)) + 2
        .endrepeat
        rts

clear:  lda #$20                    ; both pages black, MARK in the bytes never shown
        sta ptr + 1
        ldy #0
        sty ptr
@b:     tya
        and #$78
        cmp #$78
        beq @hole
        lda #0
        beq @put
@hole:  lda #MARK
@put:   sta (ptr), y
        iny
        bne @b
        inc ptr + 1
        lda ptr + 1
        cmp #$60
        bne @b
        rts

quiet:  lda #0                      ; reset both AYs
        sta AY
        sta AY2
        lda #4
        sta AY
        sta AY2
        rts

ayset:  jsr latch                   ; register A = X
        stx AY + 1
        lda #6
        bne pulse
latch:  sta AY + 1
        lda #7
pulse:  sta AY
        lda #4
        sta AY
        rts

; Wait for a whole picture (the first time for FIRST pages, or the end of a short stream). Returns with C
; clear, or C set and how it ended in A.
wait:   bit begun
        bpl poll
        inc RES + 3
        bne poll
        inc RES + 4
poll:   lda KBD
        bmi wkey
        ldx STATE                   ; before PAGES: the last pages can come in between the two
        lda PAGES
        cpx #7
        beq live
        cpx #8
        beq over
        bit begun                   ; not a stream: a clip, or nothing yet; or it was broken off
        bpl poll
        cmp #NEED                   ; (of what came before that, whole pictures are still shown)
        bcs go
        lda #1
        sec
        rts
live:   cmp need
        bcc poll
go:     lda #NEED
        sta need
        lda #$FF
        sta begun
        clc
        rts
over:   cmp #NEED                   ; all received
        bcs go
        bit begun
        bpl poll                    ; an earlier stream's end
        lda #0
        sec
        rts
wkey:   sta STROBE
        lda #2
        sec
        rts

; wait for the start of the vertical blank (from a2kit runtime/video.s): ~6 lines with no MARK,
; then the first MARK. Gives up (counted in RES+5) rather than hang without a floating bus.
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
        inc RES + 5                 ; no MARK found: flip anyway
@done:  rts
@again: dec tmp
        bne @quiet
        inc RES + 5
        rts
