; Three pieces of code share a `ret`. Each has pushed another address before. The third comes
; after a call that returns by way of a table, so it is found when the `ret` has been walked
; already. Nothing else changes there then.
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
    jr c, First
    rra
    jr c, Second
    call Late
    ld de, BackThree
    push de
    jr Leave
First:
    call Other
    ld bc, 1
    ld hl, $0101
    ld de, BackOne
    push de
    jr Leave
Second:
    call Other
    ld bc, 2
    ld hl, $0202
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
BackThree::
    ld b, 3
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
Returns:
    ret
Other:
    and 1
    ret
