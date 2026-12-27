; Two routines share their end. Early is only a guess, because one of the addresses for that jump
; is no code. Late is called for certain, but found after it. The listing shows shared code only
; once, and it must not say that this one is only a guess.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 3
    ld hl, Early
    jr z, Go
    dec a
    ld hl, Other
    jr z, Go
    ld hl, NoCode
Go:
    call Jump
    ldh a, [$FF44]
    and 2
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    call Jump
    jr Again
Jump:
    jp hl
Table:
    dw Late, Late2
Early::
    ld b, 1
    jr Shared
Other::
    ld b, 2
    ret
Late::
    ld b, 3
    jr Shared
Late2::
    ld b, 4
    ret
Shared::
    inc b
    ld a, b
    ld [$C000], a
    ret
NoCode:
    db $D3
