; A few cells of high RAM are set to a number. The loop goes on until its pointer is equal to an end
; that depends on the hardware, but is close to the start. That the one is always below the other
; does not show in the sets of values, so the store could be anywhere from $FF00 to $FFFF, on every
; register of the hardware. That says nothing about `IE`: the interrupt of the timer is never possible.
SECTION "vblank", ROM0[$40]
    reti
SECTION "timer", ROM0[$50]
    jp Timer
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
    ldh a, [$FF04]
    and 3
    add $92
    ld b, a
    ld c, $90
Fill:
    ld a, 5
    ldh [c], a
Stored::
    inc c
    ld a, c
    cp b
    jr nz, Fill
    ei
Again:
    jr Again
Timer::
    push af
    ld a, 7
    ld [$C000], a
    pop af
    reti
