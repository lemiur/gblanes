; A table of pointers to addresses, with the high byte of an address first. An unused entry is 0,
; so the first table of addresses seems to start at the very beginning of the ROM.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 1
    ldh [$FF01], a
    ldh a, [$FF01]              ; the analyzer does not know that this is 0 or 1
    ld l, a
    ld h, 0
    add hl, hl
    ld de, Pointers
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld a, [hl+]
    ld l, [hl]
    ld h, a
    call Jump
    jr Again
Jump::
    jp hl
First::
    ld a, 1
    ld [$C110], a
    ret
Second::
    ld a, 2
    ld [$C110], a
    ret
ForFirst:
    db HIGH(First), LOW(First)
ForSecond:
    db HIGH(Second), LOW(Second)
SECTION "data", ROM0[$400]
Pointers:
    dw ForFirst, ForSecond
    ds 508, 0
