; viatimer: are the card's VIA timers cycle-exact? Loaded at $6000 and run by the a2kit receiver
; (JSR); returns with CLC/RTS. Checked by viatimer_check.py against the 6522 datasheet.
;
; Each sample starts a timer (STA T1C-H or T2C-H: the write is the instruction's 4th cycle, W), waits
; k cycles, then reads a register (LDA abs: the read is its 4th cycle, so at W + 4 + k). The timers
; run from a latch of N = 20, so the samples (k = 0, 2, 3, ... 46: offsets 4, 6, 7, ... 50) cover
; the count down, the time-out at W + N + 2 = 22 (counter $FFFF, interrupt flag set), the reload to
; N and Timer 1's next time-out at 44. Eight tests on the left VIA, 46 samples each:
;   T1 free-run: T1C-L, T1C-H, IFR; T1 one-shot: IFR; T2: T2C-L, T2C-H, IFR;
;   T1C-L after INC T1C-H: two writes in back-to-back cycles (the old high byte 0, then 1), so the
;   card must time the second write by its own cycle W (INC's 6th), with latch $0114.
; Results at $5000, one block of 46 bytes per test in that order, then one byte: IFR after a fired
; one-shot T1, its flag cleared and T1L-H written, three reloads later ($00: T1L-H doesn't re-arm a
; one-shot T1, as on a 6522). Interrupts are off and IER is 0.
; Build: make -C tests/hardware SLOT=5 viatimer.bin

.ifndef SLOT
SLOT = 5
.endif
VIA  = $C000 + SLOT * $100
T1CL = VIA + 4
T1CH = VIA + 5
T1LL = VIA + 6
T1LH = VIA + 7
T2CL = VIA + 8
T2CH = VIA + 9
ACR  = VIA + 11
IFR  = VIA + 13
IER  = VIA + 14
RES  = $5000
N    = 20
NS   = 46                           ; samples per test

.macro DELAY n                      ; exactly n cycles (n = 0 or n >= 2)
  .if n .mod 2 = 1
        bit $00                     ; 3
    .repeat (n - 3) / 2
        nop
    .endrep
  .else
    .repeat n / 2
        nop
    .endrep
  .endif
.endmacro

; One test: NS samples of register rreg after a start through wreg (high byte 0), into block blk.
; With rmw, INC wreg follows: it reads wreg's high byte (0 then), writes it back, then writes 1 in
; its last cycle, which is then the start W.
.macro TEST wreg, rreg, blk, rmw
  .repeat NS + 1, k
    .if k <> 1
        lda #0
        sta wreg                    ; the start: cycle W
      .ifnblank rmw
        inc wreg                    ; or this one's 6th cycle
      .endif
        DELAY k
        lda rreg                    ; read at W + 4 + k
      .if k = 0
        sta RES + blk * NS
      .else
        sta RES + blk * NS + k - 1
      .endif
    .endif
  .endrep
.endmacro

        php
        sei
        lda #$7F
        sta IER                     ; no interrupts from the VIA
        lda #N
        sta T1LL                    ; T1 low latch
        sta T2CL                    ; T2 low latch
        lda #$40
        sta ACR                     ; T1 free-run, T2 one-shot
        TEST T1CH, T1CL, 0
        TEST T1CH, T1CH, 1
        TEST T1CH, IFR, 2
        lda #$00
        sta ACR                     ; T1 one-shot
        TEST T1CH, IFR, 3
        TEST T2CH, T2CL, 4
        TEST T2CH, T2CH, 5
        TEST T2CH, IFR, 6
        TEST T1CH, T1CL, 7, rmw
        lda #0                      ; ACR is still one-shot
        sta T1CH                    ; start: the time-out comes 22 cycles later
        DELAY 40
        lda #$40
        sta IFR                     ; clear the flag of that time-out
        lda #0
        sta T1LH                    ; a latch write: no re-arm
        DELAY 60                    ; T1 times out three more times meanwhile (W+66, +88, +110)
        lda IFR
        sta RES + 8 * NS
        lda #$7F
        sta IFR                     ; leave no flags behind
        plp
        clc                         ; carry set would send the receiver to the Monitor
        rts
