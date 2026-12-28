; Like `saved`, but the `ret` has a condition, and the code after it runs in any case. That the
; `ret` itself would lead to a saved register still has to be said.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 3
    call Save
    jr Again
Save:
    push hl
    cp 5
    jr z, .restore
    cp 4
    ret z
.restore
    pop hl
    ret
