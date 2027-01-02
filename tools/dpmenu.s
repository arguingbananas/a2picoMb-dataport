; dpmenu: the menu of the programs on the card. dpboot loads it to $6000, runs it, and then what it chose:
; it ends with A = the program's number (make_programs.py: PROGRAMS), or $FF to go back to BASIC.
; It is loaded again after each program, so it must leave that program's results at $6400 alone: at most 1 KB.

KBD    = $C000
STROBE = $C010
CLRROM = $CFFF
INVFLG = $32
INIT   = $FB2F                      ; text mode, full window
HOME   = $FC58
COUT1  = $FDF0
SLOT16 = $0300                      ; dpboot.s
SLOTN  = $0301
LAST   = $0302
NEXT   = $C080                      ; + slot * 16: the data port (dataport/dataport.h)
FRAMES = NEXT + 3
STATE  = NEXT + $A
CLIP_OK = 3
RES    = $6400                      ; dpplay2's and dpplayd's results and parameters
NFR    = $6440
EXTRA  = $6442
TRACK  = $6800                      ; dpplayd's music
TRACK_PAGES = $28                   ; up to $8FFF, below any DOS
PLAY2 = 1
PLAYD = 2
SETUP = 3
INFO  = 4
A2KIT = 5
ptr    = $06

start:  lda LAST
        cmp #PLAY2
        bne menu
        lda RES + 6
        cmp #3                      ; it had nothing to show: a clip for the Apple II to decode?
        bne menu
        jsr clip
        beq menu                    ; no clip any more
        lda NFR + 1                 ; dpplayd wants a music track: one 0 a frame is silence
        cmp #TRACK_PAGES
        bcc :+
        lda #TRACK_PAGES            ; (the first 10,240 frames, 17 minutes)
        sta NFR + 1
        lda #0
        sta NFR
:       ldx #TRACK_PAGES
        lda #>TRACK
        sta ptr + 1
        ldy #0
        sty ptr
        tya
:       sta (ptr), y
        iny
        bne :-
        inc ptr + 1
        dex
        bne :-
        lda #PLAYD
        rts

menu:   jsr INIT
        lda #$FF
        sta INVFLG
        jsr HOME
        ldx #t_name - texts
        jsr print
        jsr clip
        sta shown
        beq :+
        ldx #t_play - texts
        bne @clip
:       ldx #t_noclip - texts
@clip:  jsr print
        lda SLOTN
        ora #$C0
        sta ptr + 1
        lda #0
        sta ptr
        ldy #$15
        bit CLRROM
        lda (ptr), y                ; what the firmware can do
        bit CLRROM
        and #8
        sta wifi
        beq :+
        ldx #t_wifi - texts
        jsr print
:       ldx #t_rest - texts
        jsr print
        lda LAST                    ; how the last play ended
        cmp #PLAYD
        bne :+
        lda RES + 6
        beq :+
        ldx #t_bad - texts
        jsr print
:       bit STROBE

key:    jsr clip                    ; a clip that comes in meanwhile, over Wi-Fi, appears
        cmp shown
        bne again
        lda KBD
        bpl key
        bit STROBE
        cmp #'1' + $80
        beq play
        cmp #'2' + $80
        beq setup
        cmp #'3' + $80
        beq info
        cmp #'4' + $80
        beq a2kit
        cmp #'5' + $80
        bne key
        jsr HOME
        lda #$FF
        rts
again:  lda #0                      ; (its message is about the clip before)
        sta LAST
        jmp menu

play:   lda shown
        beq key
        lda #PLAY2
        rts
setup:  lda wifi
        beq key
        lda #SETUP
        rts
info:   lda #INFO
        rts
a2kit:  lda #A2KIT                  ; (it doesn't come back)
        rts

; A = 1 if there is a clip, and its frames are in NFR; else 0. Flags as A
clip:   ldx SLOT16
        lda STATE, x
        cmp #CLIP_OK
        bne @none
        lda FRAMES, x
        sta NFR
        lda FRAMES + 1, x
        sta NFR + 1
        lda #0
        sta EXTRA
        lda NFR
        ora NFR + 1
        beq @none
        lda #1
        rts
@none:  lda #0
        rts

; X = a text's place in texts: print it, up to its 0
print:  lda texts, x
        beq @end
        ora #$80
        jsr COUT1                   ; (keeps X)
        inx
        bne print
@end:   rts

shown:  .byte 0
wifi:   .byte 0
texts:
t_name:   .byte "A2PICOMB-DATAPORT", $0D, $0D, 0
t_play:   .byte "1 PLAY THE CLIP ON THE CARD", $0D, 0
t_noclip: .byte "  (NO CLIP ON THE CARD)", $0D, 0
t_wifi:   .byte "2 WI-FI SETUP", $0D, 0
t_rest:   .byte "3 ABOUT THIS CARD", $0D, "4 START A2KIT", $0D, "5 QUIT", $0D, 0
t_bad:    .byte $0D, "THE CLIP IS DAMAGED", $0D, 0
        .assert * - texts <= 256, error, "the texts are reached with X"
