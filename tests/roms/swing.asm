; A table of routines that ends where code starts, and only one of the routines calls that code.
; As long as the entry behind the end counts, everything is proven, and then that code shows that
; it does not count. Without it the list is less certain, and so is the code that ends the table.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wKind EQU $C000
DEF wBusy EQU $C001
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 3
    ld [wKind], a
    cp 3
    ld a, 0
    jr nz, .go
    inc a
.go:
    ld [wBusy], a
    ld a, [wBusy]
    or a
    jr nz, Again
    ld de, Again
    push de
Dispatch::
    ld a, [wKind]
    add a, a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Jump::
    jp hl
Table:
    dw First, Second, Third
Behind::
    ld [bc], a
    inc bc
    ret
First::
    ld b, 1
    ret
Second::
    ld bc, $C010
    ld a, 5
    call Behind
    ret
Third::
    ld b, 3
    ret
SECTION "no code", ROM0[$302]
Never::
    ld b, 4
    ret
