; The same routine is called twice; each caller must get its own result.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 3
    call AddFive
    ld [$C000], a
    ld a, 10
    call AddFive
    ld [$C001], a
    ldh a, [$FF04]
    call AddFive
    ld [$C002], a
.stop::
    jr .stop
AddFive::
    push bc
    ld b, 5
    add b
    pop bc
    ret
