; Two pointers that move together: the copy cannot overwrite what it reads.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 7
    ld [$C000], a
    ld hl, $C000
    ld de, $C100
    ld b, $20
.copy
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, .copy
    ld a, [$C000]
    cp 7
Still::
    jr nz, Never
    ; the same with addresses only known by their distance
    ldh a, [$FF04]
    and $F0
    ld l, a
    ld h, $C2
    ld d, h
    add 8
    ld e, a
    ld [hl], 3
    ld a, 4
    ld [de], a
    ld a, [hl]
    cp 3
Apart::
    jr nz, Never
.stop
    jr .stop
Never::
    jr Never
