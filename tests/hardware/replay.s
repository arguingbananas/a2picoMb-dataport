; replay: plays a replay-test recording (tests/replay/*.mbw) on the Mockingboard, for replay_check.py,
; which turns the recording into a table at $7000 and compares what the card plays with the replay
; test's known good output.
; Table entries are 4 bytes: L, H+1 (a wait of 5L + 1284H + 3 cycles; L = 0 means 256), then
; chip/register (bit 4 the chip; $8x resets chip x through ORB; $FF ends) and the value. The rest of
; the time from one write's first store to the next's is fixed (see the cycle counts), so the runner
; can place every write within a few cycles of its recorded time, except where the recording writes
; faster than this player can (113 cycles a write); those catch up at the next pause.
; Returns with carry clear (a2kit receiver).
; Build: make -C tests/hardware SLOT=n (cl65 -t none -C mbtest.cfg --asm-define SLOT=n)
.ifndef SLOT
SLOT = 5
.endif
VIA0   = $C000 + SLOT * $100      ; left AY; the right one is at VIA0 + $80
V_ORB  = 0
V_ORA  = 1
V_DDRB = 2
V_DDRA = 3
TABLE  = $7000
ptr    = $06

start:  php
        sei
        lda #$FF
        sta VIA0+V_DDRA
        sta VIA0+$80+V_DDRA
        lda #$07
        sta VIA0+V_DDRB
        sta VIA0+$80+V_DDRB
        lda #<TABLE
        sta ptr
        lda #>TABLE
        sta ptr+1
next:   ldy #0                  ; 2
        lda (ptr),y             ; 5  L
        tax                     ; 2
        iny                     ; 2
        lda (ptr),y             ; 5  H+1
        tay                     ; 2  = 18
wait:   dex                     ; 5L + 1284H + 3 in all
        bne wait
        dey
        bne wait
        ldy #2                  ; 2
        lda (ptr),y             ; 5  chip/register
        bmi special             ; 2 (3 taken)
        and #$10                ; 2
        asl                     ; 2
        asl                     ; 2
        asl                     ; 2
        tax                     ; 2  X = 0 (left) or $80 (right)
        lda (ptr),y             ; 5
        and #$0F                ; 2  = 26 to here
        sta VIA0+V_ORA,x        ; 5  register number: the write's time
        lda #7
        sta VIA0+V_ORB,x        ; latch
        lda #4
        sta VIA0+V_ORB,x        ; inactive
        iny
        lda (ptr),y
        sta VIA0+V_ORA,x        ; value
        lda #6
        sta VIA0+V_ORB,x        ; write
        lda #4
        sta VIA0+V_ORB,x        ; inactive
        jmp adv                 ; 48 from the first store
special:cmp #$FF                ; 2
        beq done                ; 2
        and #$10                ; 2
        asl                     ; 2
        asl                     ; 2
        asl                     ; 2
        tax                     ; 2
        lda #0                  ; 2  = 26 to here, as above
        sta VIA0+V_ORB,x        ; 5  reset: the write's time
        lda #4
        sta VIA0+V_ORB,x        ; inactive
        jmp adv                 ; 15 from the first store
adv:    clc                     ; 2
        lda ptr                 ; 3
        adc #4                  ; 2
        sta ptr                 ; 3
        bcc next                ; 3 = 13; at a page end 2 + 5 + 3 = 20
        inc ptr+1
        jmp next
done:   plp
        clc
        rts
