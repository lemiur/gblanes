; What speaks against a target can itself rest on something wrong. `Known + 1` is in the middle of
; an instruction. The code there would store a 3, which makes `Wrong` code, and that would speak
; against `Wrong + 1`. Without `Known + 1` nothing does.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wPick EQU $C000
Start:
    ld sp, $DFFF
    xor a
    ld [wPick], a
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
Store::
    ld a, 1
; $3E, $03 is `ld a, 3`.
Known:
    ld bc, $033E
    ld [wPick], a
    ret
DeepA::
    ldh a, [$FF04]
    add a, a
    ld e, a
    ld d, 0
    ld hl, InnerA
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
DeepB::
    ldh a, [$FF04]
    add a, a
    ld e, a
    ld d, 0
    ld hl, InnerB
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Pick::
    ld a, [wPick]
    add a, a
    ld e, a
    ld d, 0
    ld hl, Picked
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Fine::
    ld b, 1
    ret
Wrong:
    ld de, $0C04
    ld [$C001], a
    ret
Outer:
    dw Store, DeepA, DeepB, Pick
    dw $E3E3, $E3E3
InnerA:
    dw Fine, Known + 1
    dw $E3E3, $E3E3
InnerB:
    dw Fine, Wrong + 1
    dw $E3E3, $E3E3
Picked:
    dw Fine, Fine, Fine, Wrong
    dw $E3E3, $E3E3
