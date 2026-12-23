; livestream: read a whole live stream (Wi-Fi builds) from $C0nE and leave two check bytes for each of
; its 256-byte pages, for livestream_check.py: every byte has to arrive, once and in its place. Loaded
; at $6000 and run by the a2kit receiver (JSR); returns with CLC/RTS.
; Per page: s1 = sum of the bytes, s2 = sum of the running s1 (mod 256), at $2000 + 2 * page (up to
; 8192 pages, 2 MB). Parameter at $6440: 0 = as fast as it can (~38 KB/s with the sums), else
; a pause of about that many ms after each page (the card must hold the computer back).
; Results at $6400: +0/+1 pages read, +2 how it ended (0 all read, 1 broken off, 2 a key), +7 $A5.
; Build: make -C tests/hardware SLOT=5 livestream.bin

.ifndef SLOT
SLOT = 5
.endif
DEVSEL = $C080 + SLOT * 16
PAGES  = DEVSEL + $7
STATE  = DEVSEL + $A
STREAM = DEVSEL + $E
RES    = $6400
PAUSE  = $6440
s1     = $06
s2     = $07
ptr    = $08
have   = $FA

        lda #0
        sta RES
        sta RES + 1
        sta RES + 2
        sta RES + 7
        sta ptr
        lda #$20
        sta ptr + 1
@begin: lda $C000                   ; wait for the stream to begin (or a key)
        bmi key
        lda STATE
        cmp #7
        beq look
        cmp #8                      ; a short one may be all here already
        beq look
        cmp #4                      ; or broken off already, with some of it here
        bne @begin
        lda PAGES
        beq @begin
look:   ldx STATE                   ; the state first: the last pages can come in between the two
        lda PAGES
        bne read
        lda $C000
        bmi key
        cpx #7
        beq look
        cpx #8
        beq done                    ; all received and none left
        lda #1
        bne out
key:    sta $C010
        lda #2
        bne out
done:   lda #0
out:    sta RES + 2
        lda #$A5
        sta RES + 7
        clc
        rts

read:   sta have
page:   ldx #0
        stx s1
        stx s2
@byte:  lda STREAM
        clc
        adc s1
        sta s1
        clc
        adc s2
        sta s2
        inx
        bne @byte
        ldy #0
        lda s1
        sta (ptr), y
        iny
        lda s2
        sta (ptr), y
        clc
        lda ptr
        adc #2
        sta ptr
        bcc @n
        inc ptr + 1
@n:     inc RES
        bne @p
        inc RES + 1
@p:     ldy PAUSE
        beq @nopause
@ms:    ldx #203                    ; ~1 ms
@w:     dex
        bne @w
        dey
        bne @ms
@nopause:
        dec have
        bne page
        jmp look
