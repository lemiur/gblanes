; A routine takes its return address and puts it back. The address is its own, so it starts
; over again and again, until it has counted far enough.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $C102
    call Again
    ld sp, $C102
    ld hl, Again
    push hl
    ldh a, [$FF04]
    ld b, a
    jp Again
    ds 4, $D3
Again::
    inc b
    pop de
    dec sp
    dec sp
    ld a, b
    cp 5
    jr z, Counted
NotYet::
    push de
Back::
    ret
Counted::
    jr Counted
