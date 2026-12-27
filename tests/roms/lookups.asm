; The two halves of an address come from two tables, and what a routine selects is stored for the
; next round. At first only one address is known, and it is right. Later all three are known, but
; the two tables are taken for one, and most of the values are left out again. What was found
; before must not get lost then.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wState EQU $C000
Start:
    ld sp, $DFFF
    xor a
    ld [wState], a
Again::
    ld a, [wState]
    ld e, a
    ld d, 0
    ld hl, Next
    add hl, de
    ld a, [hl]
    ld [wState], a
    ld e, a
    ld hl, Lows
    add hl, de
    ld a, [hl]
    ld hl, Highs
    add hl, de
    ld h, [hl]
    ld l, a
Jump::
    jp hl
Next:
    db 1, 2, 0
Lows:
    db LOW(First), LOW(Second), LOW(Third)
Highs:
    db HIGH(First), HIGH(Second), HIGH(Third)

SECTION "first", ROM0[$400]
First::
    ld b, 1
    jp Again
SECTION "second", ROM0[$525]
Second::
    ld b, 2
    jp Again
SECTION "third", ROM0[$64A]
Third::
    ld b, 3
    jp Again
