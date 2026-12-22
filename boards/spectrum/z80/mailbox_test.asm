; Stage 1 mailbox test, Spectrum side (boards/spectrum/breadboard.md). Firmware: src/spectrum/mailbox_test.c
; (env "spectrum"), which prints what arrives on the serial monitor.
;
;   any key   sends the key's code to port 0x3F
;   ENTER     sends 65536 bytes 0, 1, ..., 255, 0, 1, ... as fast as the card takes them
;   BREAK     back to BASIC
;
; Port 0x7F is shown all the time: D0 = 1 the card hasn't taken the last byte yet, D1 = 1 a reply
; is waiting (stage 2). D2-D7 aren't driven, so they show whatever floats on the bus.
;
; Build (in this folder):  sjasmplus mailbox_test.asm  ->  mailbox_test.tap (BASIC + code)
; Load from TouchDuino, or LOAD "" on a 48K / 128K.

    DEVICE ZXSPECTRUM48

DATA    equ 0x3F
STATUS  equ 0x7F
LAST_K  equ 23560
FRAMES  equ 23672
AT      equ 22
END     equ 0xFF

; ---- BASIC loader: 10 CLEAR 32767: LOAD "" CODE: RANDOMIZE USR 32768
    ORG 0x6000
basic:
    db 0, 10
    dw .end - .text
.text:
    db 0xFD, "32767", 0x0E, 0, 0, 0xFF, 0x7F, 0, ':'   ; CLEAR 32767
    db 0xEF, '""', 0xAF, ':'                            ; LOAD "" CODE
    db 0xF9, 0xC0, "32768", 0x0E, 0, 0, 0x00, 0x80, 0   ; RANDOMIZE USR 32768
    db 0x0D
.end:
basic_end:

; ---- The test
    ORG 0x8000
start:
    call 0x0DAF             ; CL-ALL: clear the screen
    ld a, 2
    call 0x1601             ; print to the upper screen
    ld hl, title
    call print

main:
    res 5, (iy + 1)         ; no key yet
.wait:
    halt
    call show_status
    call 0x1F54             ; BREAK-KEY: no carry if CAPS SHIFT + SPACE
    ret nc                  ; back to BASIC
    bit 5, (iy + 1)
    jr z, .wait
    ld a, (LAST_K)
    cp 13
    jp z, burst
    call send_key
    jr main

; Show port 0x7F: the whole byte, then D0 and D1
show_status:
    ld hl, s_status
    call print
    in a, (STATUS)
    ld c, a
    call hex
    ld hl, s_busy
    call print
    ld a, c
    and 1
    call yes_no
    ld hl, s_reply
    call print
    ld a, c
    and 2
    jp yes_no

; Send the key code in A and show it
send_key:
    ld (key), a
    call send
    jr c, .busy
    ld hl, (count)
    inc hl
    ld (count), hl
    ld hl, s_sent
    call print
    ld a, (key)
    call hex
    ld a, ' '
    rst 0x10
    ld a, (key)
    cp 32
    jr c, .nochar
    cp 127
    jr nc, .nochar
    ld a, '"'
    rst 0x10
    ld a, (key)
    rst 0x10
    ld a, '"'
    rst 0x10
.nochar:
    ld hl, s_clear
    call print
    ld hl, s_count
    call print
    ld bc, (count)
    call number
    ld hl, s_clear
    jp print
.busy:
    ld hl, s_notsent
    jp print

; Send A to the card. Carry set if the card didn't take the last byte within about a second.
send:
    ld c, a
    ld hl, 0
.wait:
    in a, (STATUS)
    rra
    jr nc, .free
    dec hl
    ld a, h
    or l
    jr nz, .wait
    scf
    ret
.free:
    ld a, c
    out (DATA), a
    or a
    ret

; Send 65536 bytes 0-255 as fast as the card takes them, timed in frames (1/50 s)
burst:
    ld hl, s_burst
    call print
    ld hl, (FRAMES)
    ld (t0), hl
    ld bc, 0                ; B = 256 times round, C = the byte
.byte:
    ld hl, 0
.wait:
    in a, (STATUS)
    rra
    jr nc, .free
    dec hl
    ld a, h
    or l
    jr nz, .wait
    ld hl, s_timeout        ; the card stopped taking bytes
    call print
    jp main
.free:
    ld a, c
    out (DATA), a
    inc c
    jr nz, .byte
    djnz .byte
    ld hl, (FRAMES)
    ld de, (t0)
    or a
    sbc hl, de
    push hl
    ld hl, s_done
    call print
    pop bc
    call number
    ld hl, s_frames
    call print
    jp main

; Print the string at HL, ended by 0xFF (0 can be an AT row or column)
print:
    ld a, (hl)
    cp END
    ret z
    push hl
    rst 0x10
    pop hl
    inc hl
    jr print

; Print A as two hex digits (keeps C)
hex:
    push af
    rrca
    rrca
    rrca
    rrca
    call .nibble
    pop af
.nibble:
    and 15
    add a, '0'
    cp '9' + 1
    jr c, .digit
    add a, 7
.digit:
    push bc
    rst 0x10
    pop bc
    ret

; Print "yes" if A isn't 0, else "no "
yes_no:
    ld hl, s_yes
    or a
    jr nz, .p
    ld hl, s_no
.p:
    jp print

; Print BC in decimal (the ROM's calculator)
number:
    call 0x2D2B             ; STACK-BC
    jp 0x2DE3               ; PRINT-FP

key:    db 0
count:  dw 0
t0:     dw 0

title:
    db AT, 0, 0, "VGM sound card: mailbox test"
    db AT, 2, 0, "Any key  send its code"
    db AT, 3, 0, "ENTER    send 64K bytes 0-255"
    db AT, 4, 0, "BREAK    back to BASIC", END
s_status:   db AT, 6, 0, "Port 7F: ", END
s_busy:     db "  busy ", END
s_reply:    db "  reply ", END
s_yes:      db "yes", END
s_no:       db "no ", END
s_sent:     db AT, 8, 0, "Sent: ", END
s_count:    db AT, 9, 0, "Bytes sent: ", END
s_notsent:  db AT, 8, 0, "Card busy: byte not sent     ", END
s_clear:    db "            ", END
s_burst:    db AT, 11, 0, "Sending 65536 bytes...        "
            db AT, 12, 0, "                              ", END
s_timeout:  db AT, 11, 0, "Card stopped taking bytes!    ", END
s_done:     db AT, 11, 0, "Done: 65536 bytes in ", END
s_frames:   db " frames", END
code_end:

    EMPTYTAP "mailbox_test.tap"              ; SAVETAP appends: start a fresh file
    SAVETAP "mailbox_test.tap", BASIC, "vgmtest", basic, basic_end - basic, 10
    SAVETAP "mailbox_test.tap", CODE, "vgmtestc", start, code_end - start
