; A far call leaves the number of the bank in a cell, and reads it there again to select it. If the
; interrupt comes in between, the handler has stored another bank there, and the call goes to that
; one. The bank from the call itself is the better guess, but it is not the only one.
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
Handler:
    push af
    ld a, 5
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
SECTION "data6", ROMX[$4100], BANK[6]
    ds 16, $D3
SECTION "data7", ROMX[$4100], BANK[7]
    ds 16, $D3
SECTION "cells", WRAM0[$C100]
Number:
    db
