; The card's menu: browse the SD card's folders, play a tune, show what is playing.
; The card's commands are in PROTOCOL.md.
;
; The card's loader puts this in RAM at 0x8000 and jumps to it straight after a reset, before the
; ROM has set anything up, so it relies on nothing but the ROM's font: its own stack, IM 2
; interrupt, keyboard scan and printing. It also runs from tape (menu.tap) with the BOOT jumper off.
;
;   Q / A or 7 / 6   up / down          O / P    page up / down
;   ENTER or 8       play, open folder   0 or 5   back to the folder above
;   SPACE            stop                BREAK    to BASIC
;
; Build (in this folder):  sjasmplus menu.asm  ->  menu.bin (for the card) and menu.tap

    DEVICE ZXSPECTRUM48

DATA        equ 0x3F
STATUS      equ 0x7F

ROWS        equ 19              ; list lines, screen rows 2-20
LIST_ROW    equ 2
CACHE       equ 0xC000          ; the names on screen: ROWS entries of ENTRY bytes
ENTRY       equ 34              ;   type (0 file, 1 folder, 0xFF none), length, 32 characters
STACK       equ 0xFDFC
IM2_TABLE   equ 0xFE00          ; 257 bytes of 0xFD: the interrupt jumps to 0xFDFD
IM2_JUMP    equ 0xFDFD

ATTR_TEXT   equ 0x38            ; black on white
ATTR_SEL    equ 0x68            ; black on bright cyan
ATTR_BAR    equ 0x4F            ; bright white on blue
ATTR_HELP   equ 0x39            ; blue on white

K_UP        equ 1
K_DOWN      equ 2
K_ENTER     equ 4
K_BACK      equ 8
K_STOP      equ 16
K_PGUP      equ 32
K_PGDN      equ 64
K_EXIT      equ 128
K_MOVES     equ K_UP | K_DOWN | K_PGUP | K_PGDN

; ---- BASIC loader for the tape: 10 CLEAR 32767: LOAD "" CODE: RANDOMIZE USR 32768
    ORG 0x6000
basic:
    db 0, 10
    dw .end - .text
.text:
    db 0xFD, "32767", 0x0E, 0, 0, 0xFF, 0x7F, 0, ':'
    db 0xEF, '""', 0xAF, ':'
    db 0xF9, 0xC0, "32768", 0x0E, 0, 0, 0x00, 0x80, 0
    db 0x0D
.end:
basic_end:

    ORG 0x8000
start:
    di
    ld sp, STACK
    ld hl, code_end             ; the variables aren't in the file: clear them
    ld de, code_end + 1
    ld bc, vars_end - code_end - 1
    ld (hl), 0
    ldir
    ld a, 1
    ld (poll), a
    ; +2A/+3: ROM 3, 128: ROM 1 (the 48K ROM, for its font), RAM 0 at 0xC000. A 48K ignores both
    ld bc, 0x1FFD
    ld a, 4
    out (c), a
    ld bc, 0x7FFD
    ld a, 0x10
    out (c), a
    ; IM 2 with a table, so it works whatever is on the bus
    ld hl, IM2_TABLE
    ld de, IM2_TABLE + 1
    ld bc, 256
    ld (hl), 0xFD
    ldir
    ld a, 0xC3
    ld (IM2_JUMP), a
    ld hl, isr
    ld (IM2_JUMP + 1), hl
    ld a, IM2_TABLE >> 8
    ld i, a
    im 2
    ei

    call cls
    ld bc, 0 << 8 | 0
    ld hl, s_title
    call print_z
    call clear_eol
    ld bc, 21 << 8 | 0
    ld hl, s_help
    call print_z

.hello:                         ; wait for the card
    call hello
    jr nc, .found
    ld bc, 23 << 8 | 0
    ld hl, s_nocard
    call print_z
    call clear_eol
    ld b, 50
.wait:
    halt
    djnz .wait
    jr .hello
.found:
    ld bc, 23 << 8 | 0
    ld hl, name_buf
    call print_str
    ld hl, 0
    call load_folder
    call c, card_error

main:
    halt
    call keys
    ld (pressed), a
    and K_UP
    call nz, move_up
    call c, card_error
    ld a, (pressed)
    and K_DOWN
    call nz, move_down
    call c, card_error
    ld a, (pressed)
    and K_PGUP
    call nz, page_up
    call c, card_error
    ld a, (pressed)
    and K_PGDN
    call nz, page_down
    call c, card_error
    ld a, (pressed)
    and K_ENTER
    call nz, do_enter
    call c, card_error
    ld a, (pressed)
    and K_BACK
    call nz, do_back
    call c, card_error
    ld a, (pressed)
    and K_STOP
    call nz, do_stop
    call c, card_error
    ld a, (pressed)
    and K_EXIT
    jp nz, do_exit

    ld hl, poll                 ; ask the card what is playing twice a second
    dec (hl)
    jr nz, main
    ld (hl), 25
    call status
    call c, card_error
    jr main

isr:
    push af
    ld a, (ticks)
    inc a
    ld (ticks), a
    pop af
    ei
    reti

; ---- Talking to the card. All keep BC, DE and HL, and return carry set if the card doesn't answer.

; Send A
send:
    push hl
    push af
    ld hl, 0
.wait:
    in a, (STATUS)
    rra                         ; D0: the card hasn't taken the last byte yet
    jr nc, .free
    dec hl
    ld a, h
    or l
    jr nz, .wait
    pop af
    pop hl
    scf
    ret
.free:
    pop af
    out (DATA), a
    pop hl
    or a
    ret

; Send HL, low byte first
send_hl:
    ld a, l
    call send
    ret c
    ld a, h
    jr send

; Receive a byte into A: recv waits about 2 s, recv_slow (for loading a tune) about 20 s
recv:
    push de
    ld d, 2
    jr recv_d
recv_slow:
    push de
    ld d, 20
recv_d:
    push hl
.outer:
    ld hl, 0
.wait:
    in a, (STATUS)
    and 2                       ; D1: a reply is waiting
    jr nz, .got
    dec hl
    ld a, h
    or l
    jr nz, .wait
    dec d
    jr nz, .outer
    pop hl
    pop de
    scf
    ret
.got:
    in a, (DATA)
    pop hl
    pop de
    or a
    ret

; Receive a string (length, then up to 32 characters) into DE. Keeps HL.
recv_str:
    call recv
    ret c
    ld (de), a
    inc de
    or a
    ret z
    ld b, a
.next:
    call recv
    ret c
    ld (de), a
    inc de
    djnz .next
    ret

hello:
    ld b, 0                     ; first read anything left in the card's reply latch: with the
.drain:                         ; BOOT jumper off it can hold the loader's unused first byte
    in a, (STATUS)
    and 2
    jr z, .say
    in a, (DATA)
    djnz .drain
.say:
    ld a, 'H'
    call send
    ret c
    call recv                   ; protocol version
    ret c
    ld de, name_buf
    jr recv_str

; Open the folder the card is in, with entry HL selected
load_folder:
    ld (sel), hl
    ld a, 'C'
    call send
    ret c
    call recv
    ret c
    ld (count), a
    call recv
    ret c
    ld (count + 1), a
    ld de, path_buf
    call recv_str
    ret c
    ld bc, 1 << 8 | 0
    ld hl, path_buf
    call print_str
    ld hl, (sel)                ; the selected entry about the middle of the page
    ld de, ROWS / 2
    or a
    sbc hl, de
    jr nc, .top
    ld hl, 0
.top:
    ld (top), hl
    call clamp_top
    jr fetch_page

; top = min(top, max(0, count - ROWS))
clamp_top:
    ld hl, (count)
    ld de, ROWS
    or a
    sbc hl, de
    jr nc, .max
    ld hl, 0
.max:
    ex de, hl
    ld hl, (top)
    or a
    sbc hl, de
    ret c
    ld (top), de
    ret

; Ask the card for the names from top on, and draw them
fetch_page:
    ld hl, (top)
    ld ix, CACHE
    ld b, ROWS
.entry:
    push bc
    push hl
    ld de, (count)
    or a
    sbc hl, de
    pop hl
    jr c, .get
    ld (ix + 0), 0xFF           ; past the end
    jr .next
.get:
    ld a, 'E'
    call send
    jr c, .error
    call send_hl
    jr c, .error
    call recv
    jr c, .error
    ld (ix + 0), a
    push ix
    pop de
    inc de
    call recv_str
    jr c, .error
.next:
    ld de, ENTRY
    add ix, de
    inc hl
    pop bc
    djnz .entry
    jr draw_list
.error:
    pop bc
    scf
    ret

draw_list:
    ld ix, CACHE
    ld b, LIST_ROW
.row:
    ld c, 0
    ld a, (ix + 0)
    cp 0xFF
    jr z, .empty
    ld a, ' '
    call putc
    push ix
    pop hl
    inc hl
    call print_str
    jr .next
.empty:
    call clear_eol
.next:
    ld de, ENTRY
    add ix, de
    inc b
    ld a, b
    cp LIST_ROW + ROWS
    jr nz, .row
    ; and the highlight

draw_attrs:
    ld hl, (top)
    ld b, LIST_ROW
.row:
    push hl
    ld de, (sel)
    or a
    sbc hl, de
    ld a, ATTR_TEXT
    jr nz, .set
    ld a, ATTR_SEL
.set:
    call set_attr
    pop hl
    inc hl
    inc b
    ld a, b
    cp LIST_ROW + ROWS
    jr nz, .row
    or a
    ret

move_down:
    ld hl, (sel)
    inc hl
    ld de, (count)
    or a
    sbc hl, de
    ret nc                      ; already on the last
    add hl, de
    ld (sel), hl
    ld de, (top)
    or a
    sbc hl, de
    ld a, l
    cp ROWS
    jr c, draw_attrs
    ld hl, (top)
    inc hl
    ld (top), hl
    jp fetch_page

move_up:
    ld hl, (sel)
    ld a, h
    or l
    ret z
    dec hl
    ld (sel), hl
    ld de, (top)
    or a
    sbc hl, de
    jr nc, draw_attrs
    ld hl, (sel)
    ld (top), hl
    jp fetch_page

page_down:
    ld hl, (count)
    ld a, h
    or l
    ret z
    dec hl
    ex de, hl                   ; DE = the last entry
    ld hl, (sel)
    ld bc, ROWS
    add hl, bc
    push hl
    or a
    sbc hl, de
    pop hl
    jr c, .sel
    ex de, hl
.sel:
    ld (sel), hl
    ld hl, (top)
    add hl, bc
    ld (top), hl
    call clamp_top
    ld hl, (top)                ; keep the selection on the page
    ld bc, ROWS - 1
    add hl, bc
    ex de, hl
    ld hl, (sel)
    or a
    sbc hl, de
    jr c, .fetch
    ld (sel), de
.fetch:
    jp fetch_page

page_up:
    ld de, ROWS
    ld hl, (sel)
    or a
    sbc hl, de
    jr nc, .sel
    ld hl, 0
.sel:
    ld (sel), hl
    ld hl, (top)
    or a
    sbc hl, de
    jr nc, .top
    ld hl, 0
.top:
    ld (top), hl
    jp fetch_page

; ENTER: play the tune or open the folder
do_enter:
    ld hl, (count)
    ld a, h
    or l
    ret z
    ld hl, (sel)
    ld de, (top)
    or a
    sbc hl, de
    ld a, l
    call slot_addr
    ld a, (hl)
    ld hl, (sel)
    dec a
    jr z, .folder
    ld a, 'P'
    call send
    ret c
    call send_hl
    ret c
    call recv_slow
    ret c
    or a
    jr nz, .bad
    ld a, 1                     ; ask what is playing at once
    ld (poll), a
    ret
.bad:                           ; on the title line: the status line is redrawn twice a second
    ld bc, 22 << 8 | 0
    ld hl, s_cant
    call print_z
    call clear_eol
    or a
    ret
.folder:
    ld a, 'D'
    call send
    ret c
    call send_hl
    ret c
    jr open_reply

; 0: back to the folder above
do_back:
    ld a, 'D'
    call send
    ret c
    ld hl, 0xFFFF
    call send_hl
    ret c
open_reply:
    call recv_slow
    ret c
    ld (result), a
    call recv
    ret c
    ld l, a
    call recv
    ret c
    ld h, a
    ld a, (result)
    or a
    ret nz                      ; no folder above, or not a folder
    jp load_folder

do_stop:
    ld a, 'S'
    call send
    ret c
    call recv
    ret c
    ld a, 1
    ld (poll), a
    ret

; BREAK: tell the card, then start the ROM as if switched on (128: its own menu)
do_exit:
    ld a, 'B'
    call send
    di
    xor a
    ld bc, 0x7FFD
    out (c), a
    ld bc, 0x1FFD
    out (c), a
    im 1
    jp 0

; What is playing: the bottom two lines
status:
    ld a, 'T'
    call send
    ret c
    call recv
    ret c
    ld (state), a
    call recv
    ret c
    ld (seq), a
    call recv
    ret c
    ld (elapsed), a
    call recv
    ret c
    ld (elapsed + 1), a
    ld a, (seq)
    ld hl, last_seq
    cp (hl)
    jr z, .line
    ld (hl), a                  ; another tune: ask for its name
    ld a, 'N'
    call send
    ret c
    ld de, title_buf
    call recv_str
    ret c
    ld de, chips_buf
    call recv_str
    ret c
    call recv
    ret c
    ld (length), a
    call recv
    ret c
    ld (length + 1), a
    ld bc, 22 << 8 | 0
    ld hl, title_buf
    call print_str
.line:
    ld bc, 23 << 8 | 0
    ld a, (state)
    or a
    jr nz, .playing
    ld hl, s_stopped
    call print_z
    call clear_eol
    or a
    ret
.playing:
    ld hl, (elapsed)
    call print_time
    ld hl, s_of
    call print_z
    ld hl, (length)
    call print_time
    ld a, ' '
    call putc
    ld a, ' '
    call putc
    ld hl, chips_buf
    call print_str
    or a
    ret

card_error:
    ld bc, 23 << 8 | 0
    ld hl, s_error
    call print_z
    call clear_eol
    or a
    ret

; ---- Keyboard

; Keys to act on in A: newly pressed ones, and held moves repeated every 4 frames after 20
keys:
    call read_keys
    ld a, (held)
    cpl
    and c
    ld b, a                     ; newly pressed
    ld a, c
    ld (held), a
    and K_MOVES
    jr z, .none
    ld a, (repeat)
    inc a
    cp 20
    jr c, .count
    ld a, 16
    ld (repeat), a
    ld a, c
    and K_MOVES
    or b
    ret
.count:
    ld (repeat), a
    ld a, b
    ret
.none:
    xor a
    ld (repeat), a
    ld a, b
    ret

; The keys held now, as K_ bits in C
read_keys:
    ld hl, key_table
    ld c, 0
.key:
    ld a, (hl)
    or a
    jr z, .break
    inc hl
    in a, (0xFE)                ; the half row in A
    cpl
    and (hl)
    inc hl
    jr z, .next
    ld a, c
    or (hl)
    ld c, a
.next:
    inc hl
    jr .key
.break:                         ; CAPS SHIFT + SPACE is BREAK, not stop
    ld a, 0xFE
    in a, (0xFE)
    rra
    ret c
    ld a, c
    and K_STOP
    ret z
    ld a, c
    xor K_STOP | K_EXIT
    ld c, a
    ret

key_table:                      ; half row, key bit, K_ bit
    db 0xFB, 0x01, K_UP         ; Q
    db 0xEF, 0x08, K_UP         ; 7
    db 0xFD, 0x01, K_DOWN       ; A
    db 0xEF, 0x10, K_DOWN       ; 6
    db 0xBF, 0x01, K_ENTER      ; ENTER
    db 0xEF, 0x04, K_ENTER      ; 8
    db 0xEF, 0x01, K_BACK       ; 0
    db 0xF7, 0x10, K_BACK       ; 5
    db 0x7F, 0x01, K_STOP       ; SPACE
    db 0xDF, 0x02, K_PGUP       ; O
    db 0xDF, 0x01, K_PGDN       ; P
    db 0

; ---- Screen

cls:
    ld hl, 0x4000
    ld de, 0x4001
    ld bc, 6143
    ld (hl), 0
    ldir
    ld hl, 0x5800
    ld de, 0x5801
    ld bc, 767
    ld (hl), ATTR_TEXT
    ldir
    ld a, 7
    out (0xFE), a               ; white border
    ld a, ATTR_BAR
    ld b, 0
    call set_attr
    ld b, 22
    call set_attr
    ld b, 23
    call set_attr
    ld a, ATTR_HELP
    ld b, 21
    jr set_attr

; Row B's 32 attributes to A. Keeps BC and HL.
set_attr:
    push bc
    push hl
    ld l, b
    ld h, 0
    add hl, hl
    add hl, hl
    add hl, hl
    add hl, hl
    add hl, hl
    ld bc, 0x5800
    add hl, bc
    ld b, 32
.loop:
    ld (hl), a
    inc hl
    djnz .loop
    pop hl
    pop bc
    ret

; HL = the address of cache entry A
slot_addr:
    ld l, a
    ld h, 0
    ld d, h
    ld e, l
    add hl, hl
    add hl, hl
    add hl, hl
    add hl, hl
    add hl, hl
    add hl, de
    add hl, de
    ld de, CACHE
    add hl, de
    ret

; Character A at row B, column C, then C + 1. Nothing past column 31. Keeps B; uses DE, HL.
putc:
    ld e, a
    ld a, c
    cp 32
    ret nc
    ld a, e
    cp 32
    jr c, .other
    cp 128
    jr c, .ok
.other:
    ld a, '?'
.ok:
    ld l, a
    ld h, 0
    add hl, hl
    add hl, hl
    add hl, hl
    ld de, 0x3D00 - 32 * 8      ; the ROM's font
    add hl, de
    ex de, hl
    ld a, b
    and 0x18
    or 0x40
    ld h, a
    ld a, b
    and 7
    rrca
    rrca
    rrca
    or c
    ld l, a
    push bc
    ld b, 8
.line:
    ld a, (de)
    ld (hl), a
    inc de
    inc h
    djnz .line
    pop bc
    inc c
    ret

; The string at HL (length, characters) at row B, column C, then spaces to the end of the line
print_str:
    ld a, (hl)
    inc hl
    or a
    jr z, clear_eol
.char:
    push af
    ld a, (hl)
    inc hl
    push hl
    call putc
    pop hl
    pop af
    dec a
    jr nz, .char
clear_eol:
    ld a, c
    cp 32
    ret nc
    ld a, ' '
    call putc
    jr clear_eol

; The string at HL, ended by 0, at row B, column C
print_z:
    ld a, (hl)
    or a
    ret z
    inc hl
    push hl
    call putc
    pop hl
    jr print_z

; HL seconds as m:ss
print_time:
    xor a
    ld (minutes), a
    ld de, 60
.min:
    or a
    sbc hl, de
    jr c, .sec
    ld a, (minutes)
    inc a
    ld (minutes), a
    jr .min
.sec:
    add hl, de
    ld a, l
    ld (seconds), a
    ld a, (minutes)
    call print_dec
    ld a, ':'
    call putc
    ld a, (seconds)
    call div10
    push af
    ld a, d
    call digit
    pop af
    jr digit

; A in decimal
print_dec:
    cp 10
    jr c, digit
    call div10
    push af
    ld a, d
    call print_dec
    pop af
digit:
    add a, '0'
    jp putc

; D = A / 10, A = A mod 10
div10:
    ld d, 0
.loop:
    cp 10
    ret c
    sub 10
    inc d
    jr .loop

s_title:    db " VGM sound card", 0
s_help:     db "Q/A O/P ENTER 0:back SPACE:stop", 0
s_nocard:   db "No card found: trying again", 0
s_error:    db "The card is not answering", 0
s_cant:     db "Can't play that one", 0
s_stopped:  db "Stopped", 0
s_of:       db " / ", 0

code_end:

; ---- Variables (not in the files)
ticks:      db 0
poll:       db 0
pressed:    db 0
held:       db 0
repeat:     db 0
result:     db 0
count:      dw 0
top:        dw 0
sel:        dw 0
state:      db 0
seq:        db 0
last_seq:   db 0
elapsed:    dw 0
length:     dw 0
minutes:    db 0
seconds:    db 0
name_buf:   ds 33
path_buf:   ds 33
title_buf:  ds 33
chips_buf:  ds 33
vars_end:

    ASSERT vars_end < CACHE
    SAVEBIN "menu.bin", start, code_end - start
    EMPTYTAP "menu.tap"
    SAVETAP "menu.tap", BASIC, "vgmmenu", basic, basic_end - basic, 10
    SAVETAP "menu.tap", CODE, "vgmmenuc", start, code_end - start
