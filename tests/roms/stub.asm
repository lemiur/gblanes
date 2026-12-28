; A helper pushes the address behind its own `jp` and jumps to a routine, which returns there.
; Nothing else leads to that place.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Helper
AfterHelper::
    ld [$C001], a
    jr Again
Helper:
    push bc
    ld de, Behind
    push de
    jp Target
Behind:
    pop bc
    ld a, 1
    ret
Target:
    ldh a, [$FF04]
    and a
    jr z, .zero
    ld b, 1
    ret
.zero
    ld b, 2
    ret
