; A read through a pointer can be of each cell in a page, and the hardware copies another page to the
; sprites. What is stored there has an effect, but not what is stored behind them.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
Again:
    call Stores
    xor a
    ldh a, [$FF04]
    ld l, a
    ld h, $C1
    ld a, [hl]
    ldh [$FF42], a
    ld a, $C2
    ldh [$FF46], a
    jr Again
Stores::
    ldh a, [$FF05]
    ld [$C180], a
    ld [$C280], a
    ld [$C2A0], a           ; there are only 160 bytes of sprites
    ld [$C380], a
    ret
