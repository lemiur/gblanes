; The routine at $38 is longer than eight bytes, so it goes on over $40, where the handler of an interrupt
; would be. But this program has no interrupts, so it is a routine like any other, and $FF calls it.
INCLUDE "head.inc"
SECTION "long", ROM0[$38]
    inc b
    ld a, [$C010]
    add b
    ld [$C010], a
    ld a, b
    ldh [$FF80], a
    ret
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF05]
    ld b, a
    rst $38
After::
    ldh a, [$FF80]
    ld [$C011], a
    jr Again
