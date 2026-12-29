; A table at the end of the first bank. Nothing limits the index, so the slots go on behind $4000, and
; there it is not known which bank is there: one of two, and both hold words that lead to code. The table
; itself is in the first bank all the same, whatever comes behind it.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 1
    add 2
    ld [$2000], a
    call Number
    rlca
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld de, Again
    push de
Goes::
    jp hl
; A = a number, from one of the two ways out. Nobody can see where the second one goes.
Number:
    ld a, [$C000]
    ld b, a
    ldh a, [$FF04]
    bit 6, a
    ld a, b
    ret z
    ldh a, [$FF05]
    add LOW(Hidden)
    ld l, a
    ldh a, [$FF05]
    add HIGH(Hidden)
    ld h, a
    jp hl
Hidden:
    ld a, 1
    ret
Digs::
    ld a, 1
    ldh [$FF80], a
    ret
Hums::
    ld a, 2
    ldh [$FF80], a
    ret
Naps::
    ld a, 3
    ldh [$FF80], a
    ret
SECTION "table", ROM0[$3FF0]
Table:
    dw Digs, Hums, Naps, $FFFD, $FDFF, $FFFD, $FDFF, $FFFD
SECTION "two", ROMX[$4000], BANK[2]
    dw Naps, $FFFD, Hums, $FDFF
    ds 120, $FD
SECTION "three", ROMX[$4000], BANK[3]
    dw Hums, $FFFD, Digs, $FDFF
    ds 120, $FD
