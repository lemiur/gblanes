; `Choose` pushes the address of `Back`, and one way through it returns there at once. That `Back`
; is where to go on is told by the jump right before it: nothing else leads there. But this jump is
; only found when it is known that `Pick` returns, and where it leads depends on the hardware.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Choose
    jr Again
Choose:
    ld hl, Back
    push hl
    ldh a, [$FF04]
    ld b, a
    and 3
    jr z, Other
    ldh a, [$FF05]
    rra
    ret c
Other:
    ld a, b
    call Pick
    ldh a, [$FF05]
    ld l, a
    ldh a, [$FF06]
    ld h, a
    jp hl
Back::
    ld a, 1
    ldh [$FF81], a
    ret
Pick:
    and 1
    add a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Table:
    dw First, Second
First:
    ld b, 1
    ret
Second:
    ld b, 2
    ret
