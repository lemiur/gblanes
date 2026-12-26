; Two paths rejoin with different values in B, then a counted loop runs.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ldh a, [$FF44]
    ld c, 7
    cp $90
    jr z, .other
    ld b, 1
    jr .join
.other
    ld b, 2
.join::
    ld a, b
    ld [$C000], a
    ld a, c
    ld [$C001], a
.spin::
    ldh a, [$FF44]
    inc b
    cp b
    jr nz, .spin
    ld a, b
    ld [$C002], a
.stop::
    jr .stop
