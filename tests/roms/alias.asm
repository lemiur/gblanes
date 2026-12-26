; Two pointers can mean the same cell. What is behind one of them is not certain any
; more after a store through the other, unless they can never be equal.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ldh a, [$FF04]
    ld l, a
    ld h, $C0
    ldh a, [$FF04]
    ld e, a
    ld d, $C0
    ld a, 1
    ld [hl], a
    ld a, 2
    ld [de], a
    ld a, [hl]
    cp 1
    jr z, StillOne
Overwritten::
    nop
StillOne::
    ; Neighbours are never the same cell.
    ld [hl], 3
    inc hl
    ld [hl], 4
    dec hl
    ld a, [hl]
Neighbour::
    cp 3
    jr nz, NeverOne
    ; Nor are cells in different pages.
    ld d, $C1
    ld [hl], 5
    ld a, 6
    ld [de], a
    ld a, [hl]
OtherPage::
    cp 5
    jr nz, NeverTwo
    ; The store can also be in a routine.
    ld d, $C0
    ld [hl], 7
    call Store
    ld a, [hl]
    cp 7
    jr z, StillSeven
ByCall::
    nop
StillSeven::
    jr StillSeven
NeverOne::
    jr NeverOne
NeverTwo::
    jr NeverTwo

Store::
    ld a, 8
    ld [de], a
    ret
