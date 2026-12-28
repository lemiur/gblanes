; `Show` is executed because of the loop in it, and that ends at an address that it has pushed
; itself. The rest of it skips the byte behind the call, in the place of the return address. Where
; that place is, only the call shows.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Show
    db 7
Behind::
    jr Again
Show:
    ld a, 3
.wait
    dec a
    jr nz, .wait
    ld bc, Rest
    push bc
    ret
Filler:
    db 0
Rest:
    pop hl
    inc hl
    push hl
    ldh a, [$FF04]
    rra
    jr c, Leave
    ld b, 1
Leave:
    ret
