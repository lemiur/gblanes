; Jumps into the middle of an instruction, on purpose. The first entry of a routine hides the
; second one: `db $01` makes the two bytes of `ld a, n` the operand of `ld bc, nn`. If both ways
; in are certain, or both depend on a table that nothing limits, both are right.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call WithOne
    call WithTwo
    ldh a, [$FF04]
    ld hl, TableA
    call Dispatch
    ldh a, [$FF04]
    ld hl, TableB
    call Dispatch
    jr Again
WithOne::
    ld a, 1
    db $01
WithTwo::
    ld a, 2
    ld [$C000], a
    ret
Dispatch:
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
WithThree::
    ld a, 3
    db $01
WithFour::
    ld a, 4
    ld [$C001], a
    ret
Other::
    ld b, 1
    ret
TableA:
    dw WithThree, Other
    dw $E3E3, $E3E3
TableB:
    dw WithFour, Other
    dw $E3E3, $E3E3
