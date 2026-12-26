; The same cell is used for two things, one after the other. What it holds in between is
; only what was stored on the way there.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld c, 0
.slots
    ld a, c
    ldh [$FF90], a
    call UseSlot
    ld a, c
    add 8
    ld c, a
    cp 40
    jr nz, .slots
    ; now it is a counter
    ld a, 200
.count
    ldh [$FF90], a
    call Work
    ldh a, [$FF90]
    dec a
    jr nz, .count
.stop
    jr .stop
UseSlot:
    ldh a, [$FF44]
    and 1
    jr z, .even
    nop
.even
    ldh a, [$FF90]
    ld l, a
    ld h, $C1
SlotStore::
    ld [hl], 5
    ret
Work:
    ldh a, [$FF90]
    ld [$C000], a
    ret
