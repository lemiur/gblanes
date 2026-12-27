; A loop inside another one is entered at its start or in the middle. The outer loop leads to
; both ways in, so no value of the pointer comes from outside of all loops.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start::
    ld sp, $DFFF
    ld a, 5
    ld [$C104], a
Again:
    ldh a, [$FF04]
    and 3
    ld l, a
    ld h, $C1
    ld e, 7
    ldh a, [$FF04]
    and 1
    jr z, Middle
Top:
    xor a
Fill::
    ld [hl+], a
Middle:
    ld a, 9
    ld [hl+], a
    dec e
    jr nz, Top
    ld a, [$C104]
    cp 5
    jr z, IsSame
Changed::
    nop
IsSame:
    jr Again
