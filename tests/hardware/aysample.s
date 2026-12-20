; aysample: sample playback through the AY volume registers, as Mockingboard speech and drum players
; do it: channel A's tone and noise off (so its volume is its output level), and the volume rewritten
; every 128 cycles (7,972 Hz) from an 8-step sine, on both chips. That's a 996.5 Hz tone, but only if
; the card plays each write at the time it was made; with writes applied once per audio block
; (~1.45 ms), the tone comes out at an alias (~300 Hz) instead. ay_samples.py checks which.
; Plays NPAGES x 256 samples (4.1 s), then volume 0; returns with carry clear (a2kit receiver).
; Build: make -C tests/hardware SLOT=n (cl65 -t none -C mbtest.cfg --asm-define SLOT=n)
.ifndef SLOT
SLOT = 5
.endif
VIA0   = $C000 + SLOT * $100      ; left AY
VIA1   = VIA0 + $80               ; right AY
V_ORB  = 0
V_ORA  = 1
V_DDRB = 2
V_DDRA = 3
NPAGES = 128
pages  = $06

start:  php
        sei
        lda #$FF
        sta VIA0+V_DDRA
        sta VIA1+V_DDRA
        lda #$07
        sta VIA0+V_DDRB
        sta VIA1+V_DDRB
        lda #0                  ; reset both AYs
        jsr ctrl
        ldx #7                  ; mixer: tone and noise off
        lda #$3F
        jsr wreg
        lda #8                  ; latch channel A's volume, and leave it latched
        sta VIA0+V_ORA
        sta VIA1+V_ORA
        lda #7
        jsr ctrl
        lda #NPAGES
        sta pages
        ldy #0
; 128 cycles a sample on both paths
loop:   tya                     ; 2
        and #7                  ; 2
        tax                     ; 2
        lda sine,x              ; 4
        sta VIA0+V_ORA          ; 4
        sta VIA1+V_ORA          ; 4
        lda #6                  ; 2
        sta VIA0+V_ORB          ; 4  write
        sta VIA1+V_ORB          ; 4
        lda #4                  ; 2
        sta VIA0+V_ORB          ; 4  inactive
        sta VIA1+V_ORB          ; 4  = 38
        ldx #13                 ; 2  (38 + 74 + 2 + 14 = 128)
dl:     dex                     ; 13 x 2
        bne dl                  ; 12 x 3 + 2  = 66
        nop                     ; 2
        nop                     ; 2
        nop                     ; 2
        nop                     ; 2  = 74
        iny                     ; 2
        bne same                ; 3 / 2
        dec pages               ; 5
        beq done                ; 2
        nop                     ; 2
        jmp loop                ; 3  (2+5+2+2+3 = 14)
same:   nop                     ; 3 + 8 + 3 = 14
        nop
        nop
        nop
        jmp loop
done:   lda #0                  ; volume 0
        sta VIA0+V_ORA
        sta VIA1+V_ORA
        lda #6
        jsr ctrl
        lda #4
        jsr ctrl
        plp
        clc
        rts

ctrl:   sta VIA0+V_ORB          ; ORB control code A on both chips, then inactive
        sta VIA1+V_ORB
        lda #4
        sta VIA0+V_ORB
        sta VIA1+V_ORB
        rts

wreg:   pha                     ; register X = A, on both chips
        txa
        sta VIA0+V_ORA
        sta VIA1+V_ORA
        lda #7
        jsr ctrl
        pla
        sta VIA0+V_ORA
        sta VIA1+V_ORA
        lda #6
        jmp ctrl

; AY volume levels for 0.5 + 0.45 sin(k * 45 degrees), nearest on the AY's curve
sine:   .byte 12, 14, 15, 14, 12, 9, 5, 9
