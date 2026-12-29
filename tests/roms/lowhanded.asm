; A routine goes through three bytes and only counts the lower half of the address. The upper half
; comes from the caller, and there are two of them. If the loop was not followed, it could read any
; cell of both pages, and everything that is stored there would have an effect.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
Again:
    ld de, $C012
    call Shows
    ld de, $FF92
    call Shows
    call Stores
    jr Again
Shows:
    ld b, 3
Next:
    ld a, [de]
Reads::
    ldh [$FF42], a
    dec e
    dec b
    jr nz, Next
    ret
Stores:: ; only one of these cells is among the three
    ldh a, [$FF04]
    ldh [$FF90], a
    ldh [$FF93], a
    ld [$C013], a
    ret
