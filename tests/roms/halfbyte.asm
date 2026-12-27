; An address is stored in two cells. Then a single byte goes through a pointer that can hit
; the low half, but never the high one. The handler jumps to the address.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
Again:
    di
    ld a, LOW(Whole)
    ld [$C000], a
    ld a, HIGH(Whole)
    ld [$C001], a
    ldh a, [$FF04]
    and $04
    ld l, a
    ld h, $C0
    ld [hl], LOW(Changed)
    ei
    halt
    nop
    jr Again
Handler:
    push af
    push hl
    call Go
    pop hl
    pop af
    reti
Go:
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
Jump::
    jp hl
SECTION "a", ROM0[$210]
Whole::
    ret
SECTION "b", ROM0[$220]
Changed::
    ret
