; dplive: live hi-res pictures over Wi-Fi. A computer streams raw 8 KB hi-res pages (dpwifi.py stream)
; and this shows each one: read from $C0nE into the hidden page, then flip. It takes about 88,000
; cycles a picture, so 11.6 a second at most, of any length: nothing has to fit on the card. The
; flip doesn't wait for the vertical blank, so a moving edge can tear for one field.
; Only for the Wi-Fi firmware (a2picoMb USB-DEV-DP-WIFI). Start it before or after the computer begins;
; any key stops it.
; With FLAGS bit 7 the keys go to the computer instead (dpinput.py); only ESC stops it; with bit 6 the
; joystick and its buttons go there too, once a picture (reading it takes 3 ms).
;   $C0n7 says how many 256-byte pages of the stream can be read now; $C0nA is 7 while the stream runs
;   and 8 when all of it has come in. The end: state 8 and then no pages left (in that order: the last
;   pages can arrive between the two reads). A stream that is broken off ends the same way in state 4.
; Results at $6400: +0/+1 pictures shown, +2 how it ended (0 the stream ended, 1 it was broken off,
; 2 a key), +3/+4 times it had to wait for the network, once running; +7 $A5 when done.
; Build: make -C tools SLOT=5

.ifndef SLOT
SLOT = 5
.endif
DEVSEL = $C080 + SLOT * 16
PAGES  = DEVSEL + $7
STATE  = DEVSEL + $A
STREAM = DEVSEL + $E
KEYOUT = DEVSEL + $4                ; dataport/dp_input.h
JOYOUT = DEVSEL + $5                ; and +1; the buttons, +2, pass it on
KBD    = $C000
STROBE = $C010
BUTTON = $C061                      ; to $C063
PADDLE = $C064                      ; and $C065: bit 7 until the time is up
PTRIG  = $C070
RES    = $6400
have   = $06                        ; pages that can be read now
dst    = $07                        ; high byte of the page being filled
left   = $08                        ; pages left in this picture
begun  = $09                        ; $FF once the stream has given something
joy    = $FA                        ; and $FB

        jmp start
FLAGS:  .byte 0                     ; $6003: see above

start:  lda #0
        ldx #7
@clr:   sta RES, x
        dex
        bpl @clr
        sta have
        sta begun
        sta $C050                   ; graphics, full screen, page 1, hi-res
        sta $C052
        sta $C054
        sta $C057
        lda #$40                    ; the first picture goes into page 2

frame:  sta dst
        lda #32
        sta left
page:   lda KBD                     ; (every page, so that a key gets there soon)
        bpl :+
        jsr key
        bcs stop1
:       lda have
        bne copy
        jsr wait
        bcc copy
stop1:  jmp stop
copy:   dec have
        lda dst
        .repeat 8, i
        sta .ident(.sprintf("st%d", i)) + 2
        .endrep
        ldx #0
bytes:  .repeat 8, i
        lda STREAM
        .ident(.sprintf("st%d", i)): sta $4000 + i, x
        .endrep
        txa
        clc
        adc #8
        tax
        bne bytes
        inc dst
        dec left
        beq shown
        jmp page

shown:  inc RES                     ; a whole picture: show it
        bne @c
        inc RES + 1
@c:     lda dst                     ; $60: page 2 was filled, $40: page 1
        cmp #$60
        bne @one
        sta $C055
        lda #$20
        bne @next
@one:   sta $C054
        lda #$40
@next:  bit FLAGS
        bvc :+
        pha
        jsr stick
        pla
:       jmp frame

stop:   sta RES + 2
        sta $C051                   ; text, page 1
        sta $C054
        lda #$A5
        sta RES + 7
        clc                         ; carry set would send the receiver to the Monitor
        rts

; Wait for a page. Returns with C clear and 'have' set, or C set and how it ended in A.
wait:   lda PAGES
        bne got
        bit begun
        bpl poll
        inc RES + 3
        bne poll
        inc RES + 4
poll:   lda KBD
        bpl :+
        jsr key
        bcs out
:       ldx STATE
        lda PAGES
        bne got
        cpx #7                      ; running
        beq poll
        cpx #8                      ; all received, and none left
        beq ended
        bit begun
        bpl poll                    ; not begun yet: whatever is on the card, wait for the stream
        lda #1
        sec
        rts
ended:  bit begun
        bpl poll                    ; an earlier stream's end
        lda #0
        sec
        rts
got:    bit begun                   ; (of a stream broken off, the last pages come in state 4)
        bmi @live
        ldx STATE                   ; pages of a clip ($C0n7 is 255 then), not of a stream?
        cpx #7
        beq @live
        cpx #8
        bne poll
@live:  lda PAGES                   ; again: the stream may have begun between the two reads
        beq poll
        sta have
        lda #$FF
        sta begun
        clc
        rts

; A = a key: pass it on, or return with C set and A = 2 to stop
key:    sta STROBE
        bit FLAGS
        bpl @quit
        and #$7F
        sta KEYOUT
        cmp #$1B                    ; ESC: the computer gets it too, and knows
        beq @quit
        clc
        rts
@quit:  lda #2
        sec
out:    rts

; The joystick, both directions in one go, in a fixed time (33 cycles a round): 0-85 rounds make 0-255
stick:  lda #0
        sta joy
        sta joy + 1
        ldx #96                     ; (3,168 cycles: the circuit has settled before the next time)
        bit PTRIG
@round: lda PADDLE                  ; 4
        asl a                       ; 2
        lda joy                     ; 3
        adc #0                      ; 2
        sta joy                     ; 3
        lda PADDLE + 1              ; 4
        asl a                       ; 2
        lda joy + 1                 ; 3
        adc #0                      ; 2
        sta joy + 1                 ; 3
        dex                         ; 2
        bne @round                  ; 3
        ldy #1
@give:  lda joy, y
        cmp #85
        bcc :+
        lda #85
:       sta joy, y
        asl a
        adc joy, y                  ; (C is clear: 85 * 2 < 256)
        sta JOYOUT, y
        dey
        bpl @give
        ldx #2
        lda #0
@but:   ldy BUTTON, x
        cpy #$80                    ; C = it is pressed
        rol a
        dex
        bpl @but
        sta JOYOUT + 2
        rts
