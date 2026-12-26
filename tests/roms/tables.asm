; Three jump tables: one limited by a compare, one by a mask, one by nothing.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ldh a, [$FF04]
    cp 3
    jr nc, .skip
    ld hl, Table1
    call Index
.skip
    ldh a, [$FF04]
    and 1
    ld hl, Table2
    call Index
    ldh a, [$FF04]
    ld hl, Table3
    call Index
.stop::
    jr .stop
Index::
    add a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Table1: dw T1a, T1b, T1c
    dw T1bad
Table2: dw T2a, T2b
    dw T2bad
Table3: dw T3a, T3b, T3c
T3a:: xor a
    ret
T3b:: inc a
    ret
T3c:: dec a
    ret
T1a:: ld b, 1
    ret
T1b:: ld b, 2
    ret
T1c:: ld b, 3
    ret
T1bad:: ld b, 4
    ret
T2a:: ld c, 1
    ret
T2b:: ld c, 2
    ret
T2bad:: ld c, 3
    ret
