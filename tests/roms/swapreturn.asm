; Two routines take turns: each one leaves its own address on the stack for the other one.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFF0
    call First
    call Second
    ld hl, Second
    push hl
    jp First
    ds 4, $D3
First::
    inc b
    pop de
    ld hl, First
    push hl
    push de
    ret
    ds 4, $D3
Second::
    inc c
    ld a, c
    cp 7
    jr z, Counted
NotYet::
    pop de
    ld hl, Second
    push hl
    push de
    ret
Counted::
    jr Counted
