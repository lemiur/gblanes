; Like `ownreturn`, but in a loop, so that nothing says that the routine looks at its return address.
; It is executed, because all that it needs is known.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $C102
    xor a
    ld b, a
    call Again
    ld sp, $C102
    ld hl, Again
    push hl
    ld a, 1
    ld b, 1
    jp Again
    ds 4, $D3
Again::
    and a
    jr nz, .loop
    ret
.loop::
    pop de
    dec sp
    dec sp
    push de
    dec b
    jr nz, .loop
    ld a, LOW(Again)
    ld [$C100], a
    ld a, HIGH(Again)
    ld [$C101], a
    ld b, 1
    ld a, 1
Back::
    ret
