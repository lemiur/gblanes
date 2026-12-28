; Two paths share a `ret`. One has pushed an address once, the other several times, depending on
; the hardware. So it is not known how much is on the stack after the second one, and that is not
; followed. The listing has to say that something can be missing.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Shares
    jr Again
Shares:
    ldh a, [$FF04]
    rra
    jr c, Often
    ld hl, Once
    push hl
    jr Leave
Often:
    and 3
    inc a
    ld b, a
    ld hl, Many
More:
    push hl
    dec b
    jr nz, More
Leave:
    ret
Once::
    ld a, 1
    ret
Many::
    ret
