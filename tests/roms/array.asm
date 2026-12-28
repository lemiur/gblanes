; A jump in RAM, next to an array with an index of which nothing is known. The store to the array
; is taken to miss the jump, also as half of an address.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld bc, First
    call SetHook
Again:
    ld a, $80                   ; the analyzer does not know what this register gives back
    ldh [$FF01], a
    ldh a, [$FF01]
    ld l, a
    ld h, HIGH($C000)
Store::
    ld [hl], LOW(Mixed)
    ldh a, [$FF04]
    and 1
    jr z, Go
    ld bc, Second
    call SetHook
Go:
    call $C000
    jr Again
SetHook:
    ld a, $C3
    ld [$C000], a
    ld a, c
    ld [$C001], a
    ld a, b
    ld [$C002], a
    ret
First::
    ld a, 1
    ld [$C200], a
    ret
Second::
    ld a, 2
    ld [$C200], a
    ret
Mixed::
    ld a, 3
    ld [$C200], a
    ret
