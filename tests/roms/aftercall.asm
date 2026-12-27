; `Store` puts what it is given in a cell, but then something else can change it before the call
; is over: an interrupt handler. The caller has to know.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
Again:
    ld b, LOW(One)
    call Store
    ld b, LOW(Two)
    call Store
    ld a, [$C000]
    ld l, a
    ld h, HIGH(Two)
Jump::
    jp hl
Store:
    ld a, b
    ld [$C000], a
    ei
    nop
    di
    ret
Handler:
    push af
    ld a, LOW(ByHandler)
    ld [$C000], a
    pop af
    reti
SECTION "a", ROM0[$210]
One::
    jp Again
SECTION "b", ROM0[$220]
Two::
    jp Again
SECTION "c", ROM0[$230]
ByHandler::
    jp Again
