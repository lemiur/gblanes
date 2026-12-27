; A table without a limit, and behind it is a word that looks like one more routine. But it is
; the address of the middle of an instruction in a routine that is better known.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    ld hl, Outer
    call Dispatch
    jr Again
Dispatch:
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Known::
    ld bc, $0C04
    ld [$C000], a
    ret
Deeper::
    ldh a, [$FF04]
    ld hl, Inner
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Fine::
    ld b, 2
    ret
Outer:
    dw Known, Deeper
    dw $E3E3, $E3E3
Inner:
    dw Fine, Fine, Known + 1
    dw $E3E3, $E3E3
