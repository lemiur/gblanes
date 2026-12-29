; A few cells of high RAM are set to a number until the screen gets to a line. How many there are
; depends on the hardware, so it is only an estimate where the store can lead. `IE` is among it, but
; the loop is over long before that, and the interrupt of the timer is never possible.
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
    ld hl, $FF90
    ld b, 5
Fill:
    ld [hl], b
Stored::
    inc hl
    ldh a, [$FF44]
    cp 100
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
