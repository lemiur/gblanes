; Bank switching: a direct switch, and a far-call helper given bank and address.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 2
    ld [$2000], a
    call Two
    ld b, 3
    ld hl, Three
    call FarCall
    ld [$C000], a
    ld b, 1
    ld hl, One
    call FarCall
    ld [$C001], a
.stop::
    jr .stop
FarCall::
    ld a, b
    ld [$2000], a
    ld de, .back
    push de
    jp hl
.back::
    ret
SECTION "b1", ROMX[$4000], BANK[1]
One:: ld a, $01
    ret
SECTION "b2", ROMX[$4000], BANK[2]
Two:: ld a, $02
    ret
SECTION "b3", ROMX[$4010], BANK[3]
Three:: ld a, $03
    ret
