; A store that can hit any of 2048 cells still says something about each of them, both
; when values are followed along the paths and when all of them are collected.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ld [$C000], a
    ldh a, [$FF04]
    ld l, a
    ldh a, [$FF04]
    and 7
    add $C0
    ld h, a
    ld [hl], 5
    call Use
.stop
    jr .stop
Use::
    ld a, [$C000]
    ld l, a
    ld h, $D0
Store::
    ld [hl], 9
    ret
