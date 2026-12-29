; A routine is copied to RAM. Before that, a list on the same page is changed in steps of four, up to
; an end that can be anything. As nothing limits it, that store says nothing about the routine: it
; must not matter that only one address in four can be hit.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $06
    ld [$C0E0], a
    ld a, 3
    ld [$C0E1], a
    ld a, $C9
    ld [$C0E2], a
Again:
    ldh a, [$FF04]
    ld c, a
    ldh a, [$FF05]
    ld e, a
    call Moves
    call $C0E0
    ld a, b
    cp 3
    jr nz, Other
Same::
    jr Again
Other::
    jr Again
Moves:
    ld hl, $C010
Next:
    ld a, l
    cp e
    ret nc
    ld a, [hl]
    add a, c
    ld [hl], a
    ld a, l
    add a, 4
    ld l, a
    jr Next
