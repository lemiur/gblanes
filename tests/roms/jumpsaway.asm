; After the call the program jumps to an address of which nothing is known. What runs there can read
; everything that is not written over before.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
    call Gives
    ldh a, [$FF04]
    ld h, a
    ldh a, [$FF05]
    ld l, a
    jp hl
Gives::
    ldh a, [$FF06]
    ld b, a
    ld h, a
    ld [$C000], a
    ret
