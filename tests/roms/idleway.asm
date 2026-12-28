; A pointer goes through four records. On another way, which is never taken, it is moved by what is
; in a cell where the program stores nothing. So there is no value for that way, and there never
; will be. The way that is taken moves the pointer all the same.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ld [Records], a
    ld [Records + 8], a
    inc a
    ld [Records + 16], a
    ld [Records + 24], a
Again:
    ld hl, Records
    ld b, 4
Next:
Reads::
    ld a, [hl]
    cp 2
    jr z, Two
On:
    ldh a, [$FF05]
    and a
    jr nz, Other
    ld de, 8
    add hl, de
Count:
    dec b
    jr nz, Next
    jr Again
Two::
    ld [Seen], a
    jr On
Other::
    ld a, [Unset]
    ld e, a
    ld d, 0
    add hl, de
    jr Count
SECTION "cells", WRAM0[$C100]
Seen:
    db
Unset:
    db
SECTION "records", WRAM0[$C200]
Records:
    ds 32
