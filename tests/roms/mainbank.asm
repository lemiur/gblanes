; A far call leaves the number of the bank in a cell, and reads it there again to select it. An
; interrupt could come in between and store another number, any one, as far as can be seen here. In
; most banks there is code at that address. The best guess is still what the call itself has stored,
; and not the bank from before. The main program is at the same address in bank 1, and that is known.
; It is no better guess for that.
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $1B, $02, $02
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    ld a, 1
    ld [$2000], a
    call First
    call Other1
    ld a, 3
    call Far
    jr Again
Far:
    ld [Number], a
    nop
    ld a, [Number]
    ld [$2000], a
    ld hl, Target
Leaves::
    jp hl
; The number is that of the timer, which is off.
Handler:
    push af
    ldh a, [$FF05]
    add 3
    ld [Number], a
    pop af
    reti
SECTION "first", ROMX[$4000], BANK[1]
First::
    ld a, 1
    ldh [$FF81], a
    ret
SECTION "target", ROMX[$4100], BANK[3]
Target::
    ld a, 1
    ldh [$FF80], a
    ret
MACRO other
SECTION "other\1", ROMX[$4100], BANK[\1]
Other\1::
    ld a, \1
    ldh [$FF80], a
    ret
ENDM
    other 1
    other 2
    other 4
    other 5
    other 6
    other 7
SECTION "cells", WRAM0[$C100]
Number:
    db
