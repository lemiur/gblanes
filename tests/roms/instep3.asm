; `Hidden + 1` is in the middle of an instruction. But the way to `Hidden` leads through more
; tables without a limit than the way to `Hidden + 1`, so nothing speaks against that one. The
; table that leads to `Hidden` is right behind the first one, which seems to go on into it.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    ld hl, First
    call Dispatch
    jr Again
Dispatch:
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
One::
    ldh a, [$FF04]
    ld hl, Second
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Two::
    ldh a, [$FF04]
    ld hl, Third
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Three::
    ldh a, [$FF04]
    ld hl, Fourth
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Hidden::
    ld bc, $0C04
    ld [$C000], a
    ret
Plain::
    ld b, 2
    ret
First:
    dw One, One
Fourth:
    dw Hidden, Plain
    dw $E3E3, $E3E3
Second:
    dw Two, Hidden + 1
    dw $E3E3, $E3E3
Third:
    dw Three, Plain
    dw $E3E3, $E3E3
