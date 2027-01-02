; dpboot: what the card shows at $C800 when it is claimed through $Cn3F: it starts the menu (dpmenu) from the
; card itself, with no disk, serial cable or computer. For slot 5, at the BASIC prompt:
;   X=PEEK(53247): X=PEEK(50495): CALL 51200       let other cards go of $C800; claim it for the card's programs; start
; make_programs.py puts this and the programs into dataport/dp_programs.h. Their layout there, which load knows:
;   $C800 this code; DIR where each program is (2 bytes, from the start of it all); each program: its length, negated
;   (2 bytes), its code, which runs at $6000, then places in it that depend on the slot (2 bytes each: +$8000 = add
;   the slot number, else slot * 16) up to one whose high byte is $FF. $C0n0 goes on to the next KB, $C0n1 to the first.
; Uses: $0300-$03CF, where the part that stays is, $06-$09, and $6000 on.

CLRROM = $CFFF
CODE   = $6000
DIR    = $C950                      ; make_programs.py: BOOT
from   = $06
to     = $08

        .org $C800
        cld                         ; (the Monitor's G sets the flags from $48)
        ldx #0
:       lda stays_at, x
        sta stays, x
        inx
        cpx #stays_end - stays
        bne :-
        ldx #0
:       lda find_at, x
        sta find, x
        inx
        cpx #find_end - find
        bne :-
        jmp find                    ; (not from here: it looks at other cards, whose ROMs belong at $C800)

; ---- find the card's slot ----
find_at:
        .org CODE
find:   lda #0
        sta from
        ldx #7
@slot:  txa
        ora #$C0
        sta from + 1
        bit CLRROM                  ; reading a card's page can put its ROM at $C800: one at a time
        ldy #$13
@id:    lda (from), y
        cmp id - $10, y
        bne @next
        dey
        cpy #$10
        bcs @id
        ldy #$15
        lda (from), y
        and #32                     ; it has programs
        bne @found
@next:  dex
        bne @slot
        bit CLRROM                  ; (then what started this?)
        rts
@found: stx slotn
        txa
        asl a
        asl a
        asl a
        asl a
        sta slot16
        lda from + 1
        sta claim + 2
        jmp main
id:     .byte "A2D3"
find_end:

; ---- what stays in page 3 ----
stays_at = find_at + (find_end - find)
        .org $0300
stays:
slot16: .byte 0                     ; $0300 slot * 16   (the menu reads these)
slotn:  .byte 0                     ; $0301 slot
last:   .byte 0                     ; $0302 the program that ran last, 0 at first
main:
menu:   lda #0                      ; program 0 is the menu: it ends with A = which to run, or $FF
        jsr load
        jsr CODE
        tay
        bmi @quit
        sta last
        jsr load
        jsr CODE
        jmp menu
@quit:  clc                         ; back to BASIC (carry clear: or to the a2kit receiver)
        rts

; Program A to $6000
load:   asl a
        tax
        bit CLRROM
claim:  bit $C03F                   ; $Cn3F
        ldy slot16
        sta $C081, y                ; to the first KB
        lda DIR, x
        sta from
        lda DIR + 1, x
        pha
        and #3
        ora #$C8
        sta from + 1
        pla
        lsr a
        lsr a
        tax
        beq @at
@skip:  sta $C080, y
        dex
        bne @skip
@at:    jsr byte
        sta left
        jsr byte
        sta left + 1
        stx to                      ; (byte leaves X = 0)
        lda #>CODE
        sta to + 1
@copy:  jsr byte
        sta (to, x)
        inc to
        bne :+
        inc to + 1
:       inc left
        bne @copy
        inc left + 1
        bne @copy
@slots: jsr byte                    ; what depends on the slot
        sta to
        jsr byte
        cmp #$FF
        beq @end
        asl a                       ; carry: add the slot number
        php
        lsr a
        clc
        adc #>CODE
        sta to + 1
        lda slot16
        plp
        bcc :+
        lda slotn
:       clc
        adc (to, x)
        sta (to, x)
        jmp @slots
@end:   bit CLRROM
        rts

; The next byte, in A. X = 0
byte:   ldx #0
        lda (from, x)
        inc from
        bne @r
        inc from + 1
        ldy from + 1
        cpy #$CC
        bne @r
        ldy #$C8
        sty from + 1
        ldy slot16
        sta $C080, y                ; the next KB
@r:     rts
left:   .word 0
stays_end:
        .assert stays_end <= $03D0, error, "page 3 is free up to $03CF"
