; dpa2kit: starts a2kit's receiver from the card, so that no boot disk is needed (the card's menu: START A2KIT).
; a2kit-boot.img is a2kit 2.2.0's boot.bin (https://github.com/arguingbananas/a2kit, MIT), unchanged: 115200 baud, a Super
; Serial Card in slot 2. This does what its boot sector does: the receiver to $0800, the loop that restarts it at $0980.
; It doesn't come back to the menu. A key at the receiver goes to the Monitor; 980G starts it again.

RECEIVER = $0800
RESTART  = $0980
HEAD     = 4                        ; boot.bin: the sector count and a jump, then the receiver
SETKBD   = $FE89
SETVID   = $FE93

        sei                         ; as after a reset: no timer left running may interrupt it
        cld
        ldx #$FF
        txs
        jsr SETVID                  ; away from any DOS
        jsr SETKBD
        ldy #0
:       lda image + HEAD, y
        sta RECEIVER, y
        iny
        bne :-
:       lda image + HEAD + $100, y  ; up to the loop; zeros after the receiver
        sta RECEIVER + $100, y
        iny
        cpy #<(RESTART - HEAD)
        bne :-
        ldy #$7F
:       lda image + $180, y
        sta RESTART, y
        dey
        bpl :-
        jmp RESTART
image:  .incbin "a2kit-boot.img"
