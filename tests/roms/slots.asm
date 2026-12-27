; Two addresses are stored through the same pointer, one right after the other. It can lead to
; either of two places. Only the second address is left there.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ld a, LOW(Before)
    ld [$C010], a
    ld a, HIGH(Before)
    ld [$C011], a
    ldh a, [$FF04]
    and $10
    add a, $10
    ld l, a
    ld h, $C0
    ld [hl], LOW(First)
    inc hl
    ld [hl], HIGH(First)
    dec hl
    ld [hl], LOW(Second)
    inc hl
    ld [hl], HIGH(Second)
    ld a, [$C010]
    ld l, a
    ld a, [$C011]
    ld h, a
Use::
    ld a, [hl]
    ld [$C000], a
    jr Again
SECTION "a", ROM0[$203]
First:
    db 1
SECTION "b", ROM0[$340]
Second:
    db 2
SECTION "c", ROM0[$517]
Before:
    db 3
