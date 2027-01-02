; dpinfo: which slot the data port card is in, its firmware, and what that can do.
; Looks for the ID "A2D3" at $Cn10 in slots 7 to 1, copies the card's list ($Cn10-$Cn3F) and shows it on the
; text screen. It finds the slot by itself, so SLOT isn't used. From BASIC or the Monitor: load at $6000, run
; there; it waits for a key. dpinfo.py runs it through the a2kit receiver and prints the list on the computer.
; Results: RES +0 slot (0: no card), +1 $A5 when they are complete, +$10 the 48 bytes of the list.
; Draws on the text page itself through COUT1 ($FDF0), past any DOS hooks.
; Build: make -C tools

KBD    = $C000
STROBE = $C010
CLRROM = $CFFF
INIT   = $FB2F                      ; text mode, full window
HOME   = $FC58
COUT1  = $FDF0
RES    = $6400
LIST   = RES + $10
ptr    = $06
num    = $08                        ; and $09

        jmp start
wait:   .byte 1                     ; $6003: 1 = wait for a key (dpinfo.py makes it 0)

start:  lda #0
        sta RES
        sta RES + 1
        sta ptr
        ldx #7
slot:   txa
        ora #$C0
        sta ptr + 1
        bit CLRROM                  ; reading a card's page can put its ROM at $C800: one at a time
        ldy #$13
@id:    lda (ptr), y
        cmp id - $10, y
        bne next
        dey
        cpy #$10
        bcs @id
        stx RES                     ; found
        ldy #$2F
        lda #$10
        sta ptr
@copy:  lda (ptr), y
        sta LIST, y
        dey
        bpl @copy
        bmi show
next:   dex
        bne slot

show:   bit CLRROM                  ; let go of $C800
        lda #$A5
        sta RES + 1
        jsr INIT
        jsr HOME
        ldx #t_name - texts
        jsr print
        lda RES
        bne :+
        ldx #t_none - texts
        jsr print
        jmp done
:       ldx #t_slot - texts
        jsr print
        lda RES
        ldx #0
        jsr decimal
        lda LIST + 4                ; the list's version, 0 in firmware from before it
        bne :+
        ldx #t_old - texts
        jsr print
        jmp done
:       ldx #t_firm - texts
        jsr print
        ldy #$10
@v:     lda LIST, y
        beq @vend
        cmp #'a'                    ; an Apple II+ has no lower case
        bcc :+
        and #$DF
:       ora #$80
        jsr COUT1                   ; (keeps Y)
        iny
        cpy #$30
        bne @v
@vend:  ldx #t_store - texts
        jsr print
        lda LIST + 6
        ldx LIST + 7
        jsr decimal
        ldx #t_wifi - texts
        lda #1
        jsr feature
        ldx #t_setup - texts
        lda #8
        jsr feature
        ldx #t_input - texts
        lda #16
        jsr feature
        ldx #t_upd - texts
        lda #2
        jsr feature
        ldx #t_crash - texts
        lda #4
        jsr feature

done:   lda wait
        beq @out
        ldx #t_key - texts
        jsr print
        bit STROBE
@key:   lda KBD
        bpl @key
        bit STROBE
        jsr HOME
@out:   clc                         ; carry clear: the receiver listens again
        rts

; X = a text, A = its bit in the features: the text, then YES or NO
feature:
        pha
        jsr print
        pla
        ldx #t_yes - texts
        and LIST + 5
        bne print
        ldx #t_no - texts
; X = a text's place in texts: print it, up to its 0
print:  lda texts, x
        beq @end
        ora #$80
        jsr COUT1                   ; (keeps X)
        inx
        bne print
@end:   rts

; A/X = a number, low/high: print it in decimal
decimal:
        sta num
        stx num + 1
        ldx #0                      ; digits, on the stack
@digit: lda #0                      ; num / 10, remainder in A
        ldy #16
@bit:   asl num
        rol num + 1
        rol a
        cmp #10
        bcc :+
        sbc #10
        inc num
:       dey
        bne @bit
        ora #$B0
        pha
        inx
        lda num
        ora num + 1
        bne @digit
@show:  pla
        jsr COUT1
        dex
        bne @show
        rts

id:     .byte "A2D3"
texts:
t_name:  .byte "A2PICOMB-DATAPORT", $0D, 0
t_none:  .byte $0D, "NO DATA PORT CARD FOUND", 0
t_slot:  .byte $0D, "SLOT          ", 0
t_old:   .byte $0D, "FIRMWARE      DP4 OR OLDER", 0
t_firm:  .byte $0D, "FIRMWARE      ", 0
t_store: .byte $0D, "CLIP STORE KB ", 0
t_wifi:  .byte $0D, "WI-FI         ", 0
t_setup: .byte $0D, "WI-FI SETUP   ", 0
t_input: .byte $0D, "KEYS TO WI-FI ", 0
t_upd:   .byte $0D, "WI-FI UPDATES ", 0
t_crash: .byte $0D, "CRASH REPORT  ", 0
t_yes:   .byte "YES", 0
t_no:    .byte "NO", 0
t_key:   .byte $0D, $0D, "PRESS A KEY", 0
        .assert * - texts <= 256, error, "the texts are reached with X"
