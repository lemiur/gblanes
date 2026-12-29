; A read at an address of which nothing is known. It can be of any cell, and also of what is on the
; stack at that time, but not of a register.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
Again:
    call Stores
    ld a, 1
    ldh [$FF43], a
    call Pushed
    push bc
    call Reads
    pop de
    jr Again
Stores::
    ldh a, [$FF05]
    ld [$C000], a
    ret
Pushed::
    ldh a, [$FF05]
    ld b, a
    ret
Reads::
    ldh a, [$FF04]
    ld h, a
    ldh a, [$FF05]
    ld l, a
    ld a, [hl]
    ldh [$FF42], a
    ret
