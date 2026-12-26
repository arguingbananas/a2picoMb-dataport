; dpmotion: fast live hi-res pictures with sound, over Wi-Fi. The computer sends only the bytes
; that changed since the hidden page's last picture, and the sound's samples in between. There is no timer:
; the computer knows what each operation costs here in cycles, so it lays them out in time (dpmotionlib.py):
; samples evenly, and each change of pages in the vertical blank. Up to 60 pictures a second.
; An operation is a byte, one more than its place in the page OPS, and a byte for Y. Both come from the
; network, so they are never used unchecked: VALID turns any byte into the place of an operation (those that
; mean nothing, and zeros, stop the player), HIGH any PAGE into one of the hi-res pages or
; the bytes just below them. The cycles include going on to it.
; Keys are only seen in SHOW: a stream made to have none has to be stopped with Ctrl-Reset.
;   COPY n   n bytes (1-RUN); Y = where in the page the run ends (just past it)    19 + 10 n
;   PUT n    n scattered bytes of the page (1-PUTS): Y = the first one's place + 1, then the byte, and so on
;                                                                                  15 + 14 n
;   PAGE     Y = high byte of the screen page the next runs are in, less one       25 + 3 RUN
;   WAIT     Y = 1-255                                                             18 + 5 Y
;   SOUND1   Y = channel A's level, then a byte, channel B's level, 34 cycles on   67
;   SOUND2   the same, B's first. The two take turns: the channel written last is still selected
;   SHOW     Y = the page to show (0 or 1); then the pages (of 256 bytes) the next picture needs (0: the
;            end), and how far into the blank this is (21 cycles)                  73, and 5 more every 256th
; The stream begins with MAGIC, so that what an earlier one left on the card is never run.
; Results at $6400 as dplive's: +0/+1 pictures, +2 how it ended (0 the end, 1 broken off, 2 a key,
; 3 not a stream for dpmotion),
; +3/+4 waits for the network, +5 blanks not found, +7 $A5 when done.
.ifndef SLOT
SLOT = 5
.endif
DEVSEL = $C080 + SLOT * 16
PAGES  = DEVSEL + $7
STATE  = DEVSEL + $A
STREAM = DEVSEL + $E
AY     = $C000 + SLOT * 256
AY2    = AY + $80
KBD    = $C000
STROBE = $C010
RES    = $6400
KEEP   = $6500                      ; the zero page it uses is put back at the end
VALID  = $6600
HIGH   = $6700
MARK   = $9B
HIRES  = $C057
RUN    = 10
PUTS   = 5
FIRST  = 200                        ; pages in hand before it starts (or the whole of a short stream)
p      = $50                        ; RUN pointers, 1 byte apart: they end at the page's first byte
USED   = RUN * 2 + 5
need   = p + RUN * 2
phase  = need + 1
tmp    = need + 2
ptr    = need + 3

start:  ldx #USED - 1
@keep:  lda p, x
        sta KEEP, x
        dex
        bpl @keep
        lda #0
        ldx #7
@clr:   sta RES, x
        dex
        bpl @clr
        jsr clear
        ldx #0
        ldy #256 - RUN
@ptr:   sty p, x
        inx
        inx
        iny
        bne @ptr
        ldx #RUN * 2 - 2            ; (until the first PAGE)
        lda #$1F
@high:  sta p + 1, x
        dex
        dex
        bpl @high
        iny                         ; Y was 0
@valid: lda #<opbad
        sta VALID - 1, y
        tya
        cpy #$1F
        bcc @low
        cpy #$5F
        bcc @hi
@low:   lda #$1F
@hi:    sta HIGH, y
        iny
        bne @valid
        lda #<opbad
        sta VALID + $FF
        lda #$1F
        sta HIGH
        ldx #RUN + PUTS + 4
@op:    ldy places, x
        tya
        sta VALID + 1, y
        dex
        bpl @op
        lda #$FF                    ; both AYs: ports out, reset
        sta AY + 3
        sta AY2 + 3
        lda #7
        sta AY + 2
        sta AY2 + 2
        jsr quiet
        lda #7                      ; tones and noise off
        ldx #$3F
        jsr latch
        stx AY + 1
        lda #6
        jsr pulse
        lda #8                      ; the first sample begins with channel A
        jsr latch
        sta $C050
        sta $C052
        sta $C054
        sta $C057
        lda #0
        sta need                    ; becomes 1 once a stream has begun
@first: lda KBD
        bmi tokey
        ldx STATE
        lda PAGES
        cpx #7
        bne @all
        ldy #1
        sty need
        cmp #FIRST
        bcc @first
        bcs @go
@all:   cpx #8                      ; a short stream, all here
        beq @some
        lsr need                    ; broken off before it had come this far
        bcc @first
        lda #1
        jmp stop
@some:  cmp #0
        beq @first
@go:    ldx #3
@magic: lda STREAM
        cmp magic, x
        bne wrong
        dex
        bpl @magic
        jsr vsync                   ; the plan's cycles count from a blank
        ldx #4                      ; X stays 4: the AY's "inactive"
        jmp next

tokey:  jmp key

showp:  tya                         ; 2
        and #1                      ; 2
        tay                         ; 2
        sta $C054, y                ; 5
        inc RES                     ; 6
        bne @c                      ; 3, or 2 + 6
        inc RES + 1
@c:     lda KBD                     ; 4
        bmi key                     ; 2
        lda STREAM                  ; 4
        beq done                    ; 2
        ldy STREAM                  ; 4
        sta need                    ; 3
        lda PAGES                   ; 4
        cmp need                    ; 3
        bcc late                    ; 2
        jmp next                    ; 3

late:   sty phase
        inc RES + 3
        bne @w
        inc RES + 4
@w:     lda KBD
        bmi key
        ldx STATE                   ; before PAGES
        lda PAGES
        cmp need
        bcs @in
        cpx #7
        beq @w
        lda #1
        bne stop
@in:    jsr vsync                   ; as far into a blank as the plan is
        ldy phase
@d:     ldx #3
@e:     dex
        bne @e
        dey
        bne @d
        ldx #4
        jmp next

key:    sta STROBE
        lda #2
        bne stop
wrong:  lda #3
        bne stop
done:   lda KBD
        bmi key
        ldx STATE                   ; take what is left, so that nothing of it is on the card afterwards
        ldy PAGES
        bne @page
        cpx #7
        beq done
        lda #0
        beq stop
@page:  ldy #0
@byte:  lda STREAM
        iny
        bne @byte
        beq done
magic:  .byte "nMpd"                ; "dpMn", from the end
stop:   sta RES + 2
        jsr quiet
        sta $C051
        sta $C054
        ldx #USED - 1
@back:  lda KEEP, x
        sta p, x
        dex
        bpl @back
        lda #$A5
        sta RES + 7
        clc
        rts

quiet:  lda #0                      ; reset both AYs
        sta AY
        sta AY2
        lda #4
        sta AY
        sta AY2
        rts
latch:  sta AY + 1
        lda #7
pulse:  sta AY
        lda #4
        sta AY
        rts

places: .repeat RUN, i
        .byte 5 * i
        .endrepeat
        .repeat PUTS, i
        .byte <opput + 8 * i
        .endrepeat
        .byte <opwait, <oppage, <opshow, <opsnd1, <opsnd2

.macro NEXT                         ; 19
        .local j
        ldy STREAM
        lda VALID, y
        sta j + 1
        ldy STREAM
j:      jmp OPS
.endmacro
.macro SOUND other                  ; 48
        sty AY + 1
        lda #6                      ; write
        sta AY
        stx AY
        lda #other                  ; the other channel's volume register
        sta AY + 1
        lda #7                      ; select
        sta AY
        stx AY
        lda STREAM
        sta AY + 1
        lda #6
        sta AY
        stx AY
.endmacro
        .align 256
OPS:    .repeat RUN, i              ; COPY n begins 5 * (RUN - n) bytes in
        lda STREAM
        sta (p + 2 * i), y
        .endrepeat
next:   NEXT
opput:  .repeat PUTS, i
        lda STREAM
        sta (p + 2 * RUN - 2), y
        .if i < PUTS - 1
        ldy STREAM
        .endif
        .endrepeat
        NEXT
opwait: dey
        bne opwait
        NEXT
oppage: lda HIGH, y
        tay
        .repeat RUN, i
        sty p + 2 * i + 1
        .endrepeat
        NEXT
opshow: jmp showp
opbad:  jmp wrong
opsnd1: SOUND 9
        NEXT
opsnd2: SOUND 8
        NEXT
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

; as in dpav.s: ~6 lines with no MARK, then the first MARK
vsync:  lda #200
        sta tmp
@quiet: ldy #20
@q:     lda HIRES
        cmp #MARK
        beq @again
        lda HIRES
        cmp #MARK
        beq @again
        dey
        bne @q
        lda #4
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
        inc RES + 5
@done:  rts
@again: dec tmp
        bne @quiet
        inc RES + 5
        rts

        .assert opsnd2 - OPS < 256, error, "the operations must begin in one page"
        .assert * <= RES, error, "too long"
