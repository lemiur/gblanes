; A table with rows of four bytes and an index that starts at 1. The address the program
; computes with is a row in front of the table, where a small routine is.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 3
    jr z, Again
    add a, a
    add a, a
    add a, LOW(Table - 4)
    ld l, a
    adc a, HIGH(Table - 4)
    sub l
    ld h, a
    ld a, [hl+]
    ld c, [hl]
    inc hl
    ld b, [hl]
    ld h, c
    ld l, a
    call CallHl
    jr Again
One::
    ld a, 1
    ld [$C100], a
    ret
Two::
    ld a, 2
    ld [$C100], a
    ret
Three::
    ld a, 3
    ld [$C100], a
    ret
CallHl:
    jp hl
Table:
    dw One, $1234
    dw Two, $2345
    dw Three, $3456
