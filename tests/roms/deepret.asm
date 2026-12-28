; One of two addresses to return to is pushed once or several times, depending on the hardware.
; Then it is not known how much is on the stack at the `ret`. That is no reason to say that the
; program never gets there.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Pushes
AfterCall::
    jr Again
    call Pushes
Other::
    jr Again
Pushes:
    ld hl, AfterCall
    ldh a, [$FF04]
    rra
    jr c, Count
    ld hl, Other
Count:
    and 3
    inc a
    ld b, a
More:
    push hl
    dec b
    jr nz, More
Leave::
    ret
