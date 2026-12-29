; An interrupt handler reads a cell at any time while interrupts are on, also between a call and the
; store that comes right after it. It also saves A and restores it, and that does not count.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
    ld a, 1
    ldh [$FFFF], a
Again:
    di
    call Hidden
    xor a
    ld [$C000], a
    ei
    call Seen
    xor a
    ld [$C000], a
    halt
    nop
    jr Again
Hidden::
    ldh a, [$FF04]
    ld [$C000], a
    ret
Seen::
    ldh a, [$FF05]
    ld [$C000], a
    ld [$C001], a
    ret
Handler:
    push af
    ld a, [$C000]
    ldh [$FF42], a
    pop af
    reti
