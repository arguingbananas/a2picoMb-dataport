; dpsetup: set up the card's Wi-Fi from the Apple II's keyboard. No computer or USB cable needed.
; For firmware with Wi-Fi (feature 8 in the card's list, see dataport/dp_cmd.h for how it talks to the card).
; It finds the slot by itself. From BASIC or the Monitor: load at $6000, run there.
;
; An Apple II+ has no lower case, neither on its keyboard nor on the screen. So small letters are shown as plain
; capitals, and capitals in inverse; letters typed are small, ESC first makes one a capital. ESC and a digit gives
; the characters the keyboard lacks. On a IIe keys mean what they say, and ESC does the same.
; What is typed is never in the Monitor's input buffer. The password is wiped here and on the screen at RETURN.
; Build: make -C tools

ESC_KEY = $9B
LEFT    = $88
RETURN  = $8D
CTRL_X  = $98

CH     = $24
CV     = $25
INVFLG = $32
KBD    = $C000
STROBE = $C010
CMD_STATUS = $C088                  ; + slot * 16
CMD_ANSWER = $C089
CMD_CHAR   = $C08C
CMD_DO     = $C08D
CLRROM = $CFFF
VTAB   = $FC22
INIT   = $FB2F                      ; text mode, full window
HOME   = $FC58
CLREOP = $FC42                      ; clear from the cursor to the end of the screen
WAIT   = $FCA8                      ; A = $FF: about 0.17 s
MACHINE = $FBB3                     ; 6 = IIe or later
COUT1  = $FDF0

IDLE = 0
BUSY = 1
TYPING = 2
DONE = 3

ptr    = $06                        ; and $07
from   = $08                        ; and $09

ANSWER = $6C00                      ; up to 560 characters
TYPED  = $6F00                      ; what is being typed, with a 0 at its end: 63 + 1
NAME   = $6F40                      ; the other network's name: 32 + 1

.macro say text
        lda #<text
        ldy #>text
        jsr print
.endmacro

        jmp start
getkey: jmp key                     ; $6003: wait for a key, A = its code with the high bit (tests replace this
ifkey:  jmp pressed                 ; $6006: carry set if one is waiting         and this, to type by themselves)

; ---- the menu ----

start:  jsr INIT
        lda #$FF
        sta INVFLG
        jsr find
        bcc menu
        jsr anykey
quit:   jsr wipe
        jsr HOME
        clc                         ; carry clear: the a2kit receiver listens again
        rts

menu:   jsr title
        jsr status
        bcs @keys
        jsr show
@keys:  say t_menu
@key:   jsr getkey
        cmp #'1' + $80
        bne :+
        jsr choose
        jmp menu
:       cmp #'2' + $80
        bne :+
        jsr forget
        jmp menu
:       cmp #'3' + $80
        beq menu
        cmp #'4' + $80
        beq quit
        bne @key

title:  jsr HOME
        say t_title
        rts

; Show what status answered: field 0 state, 1 attempts, 2 error, 3 signal, 4 address, 5 the card's name, 6 the network's
show:   say t_wifi
        lda ANSWER
        sec
        sbc #'0'
        tax
        lda states_lo, x
        ldy states_hi, x
        jsr print
        lda ANSWER
        cmp #'2'
        bcc @end                    ; no radio, or no network
        pha
        say t_network
        ldx #6
        jsr field
        jsr print_name
        pla
        cmp #'4'
        bne @why
        say t_address
        ldx #4
        jsr field
        jsr print_line
        say t_host
        ldx #5
        jsr field
        jsr print_line
        say t_signal
        ldx #3
        jsr field
        jsr print_line
        say t_dbm
@end:   rts
@why:   ldx #2                      ; why it isn't connected, when the card knows
        jsr field
        ldy #0
        lda (ptr), y
        cmp #'0'
        beq @end
        say t_last
; The last attempt's error, in words
reason: ldx #2
        jsr field
        ldy #0
        lda (ptr), y
        cmp #'2'                    ; let in, but the router gave it no address
        beq @noip
        cmp #'-'
        bne @other
        iny
        lda (ptr), y
        tax
        iny
        lda (ptr), y
        cmp #$0D
        bne @other
        cpx #'2'
        beq @none
        cpx #'3'
        beq @wrong
@other: say t_failed
        rts
@noip:  say t_noip
        rts
@none:  say t_notfound
        rts
@wrong: say t_wrong
        rts

; ---- forget ----

forget: jsr title
        say t_sure
        jsr getkey
        and #$DF                    ; (a small y too)
        cmp #'Y' + $80
        bne done
        jsr begin
        bcs problem
        lda #<c_forget
        ldy #>c_forget
        jsr send
        jsr run
        bcc done
problem:                            ; the card's own words are on the screen; let them be read
        jsr anykey
done:   rts

; ---- choose a network ----

choose: jsr title
        say t_scan
        jsr begin
        bcs problem
        lda #<c_scan
        ldy #>c_scan
        jsr send
        jsr run
        bcs problem
        jsr title
        say t_list
        lda #<ANSWER
        sta ptr
        lda #>ANSWER
        sta ptr + 1
        lda #0
        sta count
@line:  ldy #0
        lda (ptr), y                ; '*' or '-', a name, a return; 0 at the end
        beq @listed
        sta mark
        lda count
        clc
        adc #'A' + $80
        jsr COUT1
        lda #' ' + $80
        jsr COUT1
        ldx mark
        cpx #'*'
        bne :+
        lda #'*' + $80
:       jsr COUT1
        lda #' ' + $80
        jsr COUT1
        jsr next_char
        jsr print_name
        jsr newline
@skip:  ldy #0                      ; on to the next line
        lda (ptr), y
        pha
        jsr next_char
        pla
        cmp #$0D
        bne @skip
        inc count
        bne @line
@listed:
        lda count
        bne :+
        say t_nothing
:       say t_pick
@key:   jsr getkey
        cmp #CTRL_X
        beq @back
        cmp #ESC_KEY
        beq @back
        cmp #'0' + $80
        beq other
        and #$DF                    ; (a small letter too)
        sec
        sbc #'A' + $80
        bcc @key
        cmp count
        bcs @key
        sta picked
        ; its line again, for the name and whether it needs a password
        tax
        jsr field
        ldy #0
        lda (ptr), y
        sta mark
        jsr next_char
        jsr password_screen
        jsr print_name
        lda mark
        cmp #'*'
        beq :+
        lda #0                      ; an open network
        sta TYPED
        beq @send
:       lda #8
        ldx #63
        jsr password
        bcs @out
@send:  jsr title                   ; (the password is off the screen from here)
        jsr begin
        bcs @bad
        lda #<c_pick
        ldy #>c_pick
        jsr send
        lda picked
        jsr send_digit
        jmp send_password
@bad:   jsr wipe
        jmp problem
@back:
@out:   rts

other:  jsr title                   ; a network that doesn't show itself: its name has to be typed
        say t_name
        jsr help
        lda #1
        ldx #32
        jsr enter
        bcs @out
        ldx #32
:       lda TYPED, x
        sta NAME, x
        dex
        bpl :-
        jsr password_screen
        lda #<NAME
        sta ptr
        lda #>NAME
        sta ptr + 1
        jsr print_name
        say t_open
        lda #0
        ldx #63
        jsr password
        bcs @out
        jsr title
        jsr begin
        bcs @bad
        lda #<c_set
        ldy #>c_set
        jsr send
        lda #<NAME
        ldy #>NAME
        jsr send_hex
        jmp send_password
@bad:   jsr wipe
        jmp problem
@out:   rts

; The rest of a command: a space, the password in hex or - for none. Then wait until the card is connected.
send_password:
        lda #' '
        jsr send_char
        lda TYPED
        bne :+
        lda #'-'
        jsr send_char
        jmp @sent
:       lda #<TYPED
        ldy #>TYPED
        jsr send_hex
@sent:  jsr wipe
        jsr title
        say t_joining
        jsr run
        bcc @wait
        jmp problem
@wait:  lda #'.' + $80
        jsr COUT1
        lda #3                      ; about half a second
        sta count
:       lda #$FF
        jsr WAIT
        dec count
        bne :-
        jsr ifkey
        bcs @stop
        jsr status
        bcs @stop2
        lda ANSWER
        cmp #'4'
        beq @joined
        cmp #'2'                    ; between attempts: it takes two to try both kinds of security
        bne @wait
        ldx #1
        jsr field
        ldy #0
        lda (ptr), y
        cmp #'2'
        bcc @wait
        jsr newline
        jsr newline
        jsr reason
        say t_trying
        jmp anykey
@stop2: jmp anykey
@stop:  jsr getkey
@joined:
        rts                         ; the menu shows it

; ---- typing ----

password_screen:
        jsr title
        say t_for
        rts

password:                           ; A = the fewest characters, X = the most. Carry set: given up
        pha
        txa
        pha
        say t_password
        jsr help
        pla
        tax
        pla
        jsr enter
        bcc :+
        jsr wipe
        sec
:       rts

help:   lda CV                      ; the help below, the typing above it
        sta row
        clc
        adc #3
        sta CV
        lda #0
        sta CH
        jsr VTAB
        lda MACHINE
        cmp #6
        beq :+
        say t_caps
:       say t_codes
        rts

; Type into TYPED, shown from the line 'row'. A = the fewest characters, X = the most. Carry set: ctrl-X
enter:  sta least
        stx most
        lda #0
        sta length
@fresh: lda #0
        sta escape
@show:  ldx length                  ; all of it again at every key
        lda #0
        sta TYPED, x
        sta CH
        lda row
        sta CV
        jsr VTAB
        lda #<TYPED
        sta ptr
        lda #>TYPED
        sta ptr + 1
        jsr print_name
        lda #$3F                    ; a block as the cursor
        sta INVFLG
        lda #' ' + $80
        jsr COUT1
        lda #$FF
        sta INVFLG
        lda #' ' + $80              ; (and over the old one)
        jsr COUT1
@key:   jsr getkey
        cmp #CTRL_X
        bne :+
        sec
        rts
:       cmp #RETURN
        bne :+
        jmp @end
:       cmp #ESC_KEY
        bne :+
        sta escape
        beq @key
:       cmp #LEFT
        beq @back
        cmp #$FF                    ; DELETE, on a IIe
        beq @back
        cmp #' ' + $80
        bcc @key                    ; other control characters
        and #$7F
        ldx escape
        beq @plain
        cmp #'1'
        bcc @store
        cmp #'9'
        bcs @letter
        tax
        lda codes - '1', x
        bne @store
@letter:
        cmp #'a'                    ; ESC and a letter: a capital
        bcc @store
        cmp #'z' + 1
        bcs @store
        and #$DF
        bne @store
@plain: ldx MACHINE
        cpx #6
        beq @store                  ; a IIe has both kinds
        cmp #'A'
        bcc @store
        cmp #'Z' + 1
        bcs @store
        ora #$20
@store: ldx length
        cpx most
        bcs @full
        sta TYPED, x
        inc length
        jmp @fresh
@full:  jsr beep
        jmp @fresh
@back:  lda length
        beq @again
        dec length
@again: jmp @fresh
@end:   lda length
        cmp least
        bcc @short
        cmp #0                      ; none at all, where that is allowed: an open network
        beq @ok
        ldx most
        cpx #63
        bne @ok
        cmp #8
        bcs @ok
@short: jsr beep
        jmp @fresh
@ok:    clc
        rts

beep:   lda #$87
        jmp COUT1

wipe:   lda #0
        ldx #63
:       sta TYPED, x
        dex
        bpl :-
        rts

; ---- the card ----

; The slot with a card that takes commands. Carry set: none, and says so
find:   lda #0
        sta ptr
        ldx #7
@slot:  txa
        ora #$C0
        sta ptr + 1
        bit CLRROM                  ; reading a card's page can put its ROM at $C800: one at a time
        ldy #$13
@id:    lda (ptr), y
        cmp id - $10, y
        bne @next
        dey
        cpy #$10
        bcs @id
        ldy #$14
        lda (ptr), y                ; the list's version: 0 in old firmware, which has no list
        beq @old
        iny
        lda (ptr), y
        and #8
        beq @old
        txa
        asl a
        asl a
        asl a
        asl a
        sta slot16
        bit CLRROM
        clc
        rts
@next:  dex
        bne @slot
        bit CLRROM
        jsr title
        say t_nocard
        sec
        rts
@old:   bit CLRROM
        jsr title
        say t_nowifi
        sec
        rts

status: jsr begin
        bcs @out
        lda #<c_status
        ldy #>c_status
        jsr send
        jsr run
@out:   rts

begin:  ldx slot16
        lda #1
        sta CMD_DO, x
        jsr ready
        bcs @out
        cmp #TYPING
        clc
        beq @out
        jmp silent
@out:   rts

; Run the command that was sent and fetch its answer. Carry set: refused, and the card's reason is on the screen
run:    ldx slot16
        lda #2
        sta CMD_DO, x
        jsr ready
        bcs @out
        pha
        lda #<ANSWER
        sta ptr
        lda #>ANSWER
        sta ptr + 1
        ldx slot16
@char:  lda CMD_ANSWER, x
        ldy #0
        sta (ptr), y
        tay
        beq @end
        jsr next_char
        lda ptr + 1
        cmp #>TYPED                 ; (more than a card sends)
        bcc @char
@end:   pla
        cmp #DONE
        clc
        beq @out
        say t_refused
        lda #<ANSWER
        sta ptr
        lda #>ANSWER
        sta ptr + 1
        jsr print_line
        sec
@out:   rts

; Wait until the card isn't busy: A = how it is. Carry set: it took more than about 20 s, and says so
ready:  lda #0
        sta count
        sta count + 1
        lda #15
        sta count + 2
@look:  lda CMD_STATUS, x
        cmp #BUSY
        clc
        bne @is
        inc count
        bne @look
        inc count + 1
        bne @look
        dec count + 2
        bne @look
        beq silent
@is:    rts

silent: ldx slot16
        lda #3                      ; cancel
        sta CMD_DO, x
        say t_silent
        sec
        rts

send:   sta from                    ; A/Y = a text with a 0 at its end
        sty from + 1
        ldy #0
:       lda (from), y
        beq @out
        jsr send_char
        iny
        bne :-
@out:   rts

send_char:
        ldx slot16
        sta CMD_CHAR, x
        rts

send_hex:                           ; the same, each character as two hex digits
        sta from
        sty from + 1
        ldy #0
@char:  lda (from), y
        beq @out
        pha
        lsr a
        lsr a
        lsr a
        lsr a
        jsr send_digit
        pla
        and #$0F
        jsr send_digit
        iny
        bne @char
@out:   rts

send_digit:
        cmp #10
        bcc :+
        adc #6                      ; (and the carry)
:       adc #'0'
        bne send_char

; ptr = line X of the answer
field:  lda #<ANSWER
        sta ptr
        lda #>ANSWER
        sta ptr + 1
@line:  dex
        bmi @out
@char:  ldy #0
        lda (ptr), y
        beq @out
        pha
        jsr next_char
        pla
        cmp #$0D
        bne @char
        beq @line
@out:   rts

next_char:
        inc ptr
        bne :+
        inc ptr + 1
:       rts

; ---- the screen and the keyboard ----

print:  sta from                    ; A/Y = a text with a 0 at its end
        sty from + 1
        ldy #0
:       lda (from), y
        beq @out
        ora #$80
        jsr COUT1                   ; (keeps X and Y)
        iny
        bne :-
        inc from + 1
        bne :-
@out:   rts

newline:
        lda #RETURN
        jmp COUT1

; The text at ptr up to a return or 0, which are left alone: everything in capitals
print_line:
        ldy #0
@char:  lda (ptr), y
        beq @out
        cmp #$0D
        beq @out
        cmp #'a'
        bcc :+
        and #$DF
:       ora #$80
        jsr COUT1
        iny
        bne @char
@out:   rts

; The same for a name or password, where small and capital letters differ: capitals in inverse, and the characters
; the screen doesn't have as the inverse digit that ESC needs for them
print_name:
        ldy #0
@char:  lda (ptr), y
        beq @out
        cmp #$0D
        beq @out
        cmp #'A'
        bcc @plain
        cmp #'Z' + 1
        bcc @inverse
        ldx #7
@find:  cmp codes, x
        beq @code
        dex
        cpx #3                      ; (the first three are on the screen)
        bcs @find
        cmp #'a'
        bcc @plain
        and #$DF
@plain: ora #$80
        jsr COUT1
@next:  iny
        bne @char
@out:   rts
@code:  txa
        clc
        adc #'1'
@inverse:
        ldx #$3F
        stx INVFLG
        ora #$80
        jsr COUT1
        ldx #$FF
        stx INVFLG
        bne @next

anykey: say t_key
        jmp getkey

key:    lda KBD
        bpl key
        bit STROBE
        rts

pressed:
        lda KBD
        asl a
        rts

id:     .byte "A2D3"
codes:  .byte "[", $5C, "_`{|}~"     ; ESC 1 to ESC 8
c_status: .byte "wifi status", 0
c_scan:   .byte "wifi scan", 0
c_forget: .byte "wifi forget", 0
c_pick:   .byte "wifi pick ", 0
c_set:    .byte "wifi set ", 0
states_lo: .byte <t_s0, <t_s1, <t_s2, <t_s3, <t_s4
states_hi: .byte >t_s0, >t_s1, >t_s2, >t_s3, >t_s4
t_title:  .byte "A2PICOMB-DATAPORT SETUP", $0D, $0D, 0
t_wifi:   .byte "WI-FI    ", 0
t_s0:     .byte "THIS CARD HAS NO RADIO", $0D, 0
t_s1:     .byte "NO NETWORK CHOSEN", $0D, 0
t_s2:     .byte "NOT CONNECTED", $0D, 0
t_s3:     .byte "CONNECTING", $0D, 0
t_s4:     .byte "CONNECTED", $0D, 0
t_network: .byte "NETWORK  ", 0
t_address: .byte $0D, "ADDRESS  ", 0
t_host:   .byte $0D, "CARD     ", 0
t_signal: .byte $0D, "SIGNAL   ", 0
t_dbm:    .byte " DBM", $0D, 0
t_last:   .byte $0D, "LAST TRY:", $0D, 0
t_wrong:  .byte "WRONG PASSWORD", $0D, 0
t_notfound: .byte "NETWORK NOT FOUND", $0D, 0
t_noip:   .byte "THE ROUTER GAVE NO ADDRESS", $0D, 0
t_failed: .byte "UNABLE TO CONNECT. CHECK THE PASSWORD", $0D, 0
t_menu:   .byte $0D, "1 CHOOSE A NETWORK", $0D, "2 FORGET THE NETWORK", $0D, "3 LOOK AGAIN", $0D, "4 QUIT", $0D, 0
t_sure:   .byte "FORGET THE NETWORK AND ITS PASSWORD?", $0D, $0D, "Y = YES, ANY OTHER KEY = NO ", 0
t_scan:   .byte "LISTENING FOR NETWORKS...", 0
t_list:   .byte "* = NEEDS A PASSWORD", $0D, 0
t_nothing: .byte "NO NETWORKS HEARD", $0D, 0
t_pick:   .byte "PICK A LETTER. 0 = TYPE ANOTHER NAME,", $0D, "ESC = BACK ", 0
t_name:   .byte "TYPE THE NETWORK'S NAME", $0D, 0
t_for:    .byte "NETWORK  ", 0
t_open:   .byte $0D, "(ONLY RETURN = NO PASSWORD)", 0
t_password: .byte $0D, $0D, "TYPE THE PASSWORD (8 TO 63 CHARACTERS)", $0D, 0
t_caps:   .byte "LETTERS ARE SMALL. ESC, THEN A LETTER:", $0D, "A CAPITAL, SHOWN IN INVERSE.", $0D, 0
t_codes:  .byte "ESC, THEN A DIGIT:", $0D
          .byte "1 [   2 ", $5C, "   3 _   4 BACK QUOTE", $0D
          .byte "5 OPENING BRACE   6 VERTICAL BAR", $0D
          .byte "7 CLOSING BRACE   8 TILDE", $0D
          .byte "(4 TO 8 SHOW AS AN INVERSE DIGIT)", $0D, $0D
          .byte "LEFT ARROW = BACK, CTRL-X = GIVE UP", 0
t_joining: .byte "CONNECTING. THIS CAN TAKE A MINUTE.", $0D, "ANY KEY = BACK TO THE MENU", $0D, $0D, 0
t_trying: .byte $0D, "THE CARD GOES ON TRYING.", $0D, 0
t_refused: .byte $0D, "REFUSED: ", 0
t_silent: .byte $0D, "THE CARD DOES NOT ANSWER", $0D, 0
t_nocard: .byte "NO DATA PORT CARD FOUND", $0D, 0
t_nowifi: .byte "THIS CARD'S FIRMWARE HAS NO WI-FI SETUP", $0D, 0
t_key:    .byte $0D, "PRESS A KEY ", 0

slot16:  .byte 0
count:   .res 3
mark:    .byte 0
picked:  .byte 0
row:     .byte 0
least:   .byte 0
most:    .byte 0
length:  .byte 0
escape:  .byte 0
        .assert * <= ANSWER, error, "the program runs into its buffers"
