; `Save` pushes a register and pops it before it returns, except where a value is one that no
; caller has. If the return there were taken, it would go to the saved register.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ld hl, $C010
    ldh a, [$FF04]
    and 3
    call Save
    jr Again
Save:
    push hl
    cp 4
    jr z, Never
    pop hl
    ret
Never:
    inc a
    ret
