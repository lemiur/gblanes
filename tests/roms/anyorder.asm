; Two helpers that jump through the same table, each called from two places. One place limits the
; index, the other does not, and they come in both orders. What one copy of a jump proves is
; proven, whichever copy is looked at last.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 1
    call Helper
    ldh a, [$FF01]
    call Helper
    ldh a, [$FF01]
    call Other
    ldh a, [$FF04]
    and 1
    call Other
    jr Again
Helper:
    ld hl, Table
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
SureFirst::
    jp hl
Other:
    ld hl, Table
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
SureLast::
    jp hl
Table:
    dw First, Second, Third
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
Third::
    ld b, 3
    ret
