; Enables VBlank and Timer only. The VBlank handler changes a flag the main
; program waits for, and saves and restores another cell.
SECTION "vb", ROM0[$40]
    jp VBlank
SECTION "stat", ROM0[$48]
    jp Never
SECTION "tm", ROM0[$50]
    reti
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF85], a
    ld a, 9
    ldh [$FF86], a
    ldh a, [$FF85]
    ld [$C000], a
    ld a, 1
    ldh [$FFFF], a
    ldh a, [$FFFF]
    or 4
    ldh [$FFFF], a
    ei
.wait::
    ldh a, [$FF85]
    and a
    jr z, .wait
    ldh a, [$FF86]
    ld [$C001], a
.stop::
    jr .stop
VBlank::
    push af
    ldh a, [$FF86]
    push af
    ld a, 5
    ldh [$FF86], a
    ld a, 1
    ldh [$FF85], a
    pop af
    ldh [$FF86], a
    pop af
    reti
Never::
    reti
