; `Middle` stores nothing in the two cells. It passes on what it got from its caller, but before
; `di` an interrupt can come, and its handler stores another address there.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
Again:
    ld a, LOW(Mine)
    ld [$C000], a
    ld a, HIGH(Mine)
    ld [$C001], a
    call Middle
    jr Again
Middle:
    ei
    nop
    di
    call Go
    ret
Go:
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
Jump::
    jp hl
Handler:
    push af
    ld a, LOW(ByHandler)
    ld [$C000], a
    ld a, HIGH(ByHandler)
    ld [$C001], a
    pop af
    reti
SECTION "a", ROM0[$210]
Mine::
    ret
SECTION "b", ROM0[$320]
ByHandler::
    ret
