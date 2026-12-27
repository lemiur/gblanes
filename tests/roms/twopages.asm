; Two routines share the end of a jump through a table, and each brings its own table. Only one
; index is known, so both tables have to be read on, each from its own start to its own end.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wKind EQU $C000
Start:
    ld sp, $DFFF
Again:
    ld a, 1
    ld [wKind], a
    call Choose
    ldh a, [$FF04]
    ld b, a
    ldh a, [$FF44]
    add a, b
    ld [wKind], a
    call Choose
    jr Again
Choose:
    ldh a, [$FF04]
    rrca
    jr c, UseB
UseA:
    ld a, [wKind]
    add a, a
    add a, LOW(TableA)
    ld h, HIGH(TableA)
    jr Go
UseB:
    ld a, [wKind]
    add a, a
    add a, LOW(TableB)
    ld h, HIGH(TableB)
Go:
    ld l, a
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl

SECTION "a", ROM0[$310]
TableA:
    dw A0, A1, A2
A0::
    ld b, 1
    ret
A1::
    ld b, 2
    ret
A2::
    ld b, 3
    ret

SECTION "b", ROM0[$350]
TableB:
    dw B0, B1, B2, B3
B0::
    ld c, 1
    ret
B1::
    ld c, 2
    ret
B2::
    ld c, 3
    ret
B3::
    ld c, 4
    ret
