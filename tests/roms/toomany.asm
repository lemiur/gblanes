; Two pieces of code share a `ret`, and each has pushed another address before. The third one is
; found later, and has 510 more addresses. Those are too many to look at, but the first two still
; lead where they led before.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Shares
    jr Again
Shares:
    ldh a, [$FF04]
    rra
    jp c, First
    rra
    jp c, Second
    call Late
FOR N, 510
    ld de, Returns + N
    push de
    ldh a, [$FF04]
    rra
    jp c, Leave
    pop de
ENDR
    ret
First:
    ld de, BackOne
    push de
    jr Leave
Second:
    ld de, BackTwo
    push de
Leave:
    ldh a, [$FF04]
    rra
    jr c, Last
    ld a, 1
    ld [$C000], a
Last:
    ret
BackOne::
    ld b, 1
    ret
BackTwo::
    ld b, 2
    ret
Late:
    and 1
    add a, a
    ld c, a
    ld b, 0
    ld hl, Table
    add hl, bc
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Table:
    dw Returns, Returns
Returns::
REPT 510
    ret
ENDR
