; Three pieces of code share a `ret`. Two have pushed an address, and the third as much as it
; pops again, but how much that is depends on the hardware. So it returns to the caller, and what
; it leaves in C counts there.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Shares
    ld a, c
    cp 3
Unchanged::
    jr nz, Again
Third::
    ldh [$FF80], a
    jr Again
Shares:
    ldh a, [$FF04]
    rra
    jr c, First
    rra
    jr c, Second
    ldh a, [$FF04]
    and 7
    inc a
    ld b, a
    ld c, a
    ld de, $1234
.push
    push de
    dec b
    jr nz, .push
.pop
    pop hl
    dec c
    jr nz, .pop
    ld c, 3
    jr Leave
First:
    ld c, 1
    ld de, BackOne
    push de
    jr Leave
Second:
    ld c, 1
    ld de, BackTwo
    push de
Leave:
    ret
BackOne::
    ld c, 1
    ret
BackTwo::
    ld c, 1
    nop
    ret
