; The last call has a table behind it, and one of its entries is no code. So it is not known everywhere
; that the program goes from there. But no code stands behind this call, so none is missing there: it
; says nothing against the list of `Do`, whose two callers are both known.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [$C000], a
    call Do
    ld a, 1
    ld [$C000], a
    call Do
    ldh a, [$FF04]
    and 1
    call Dispatch
    dw Again, Nonsense
Again::
    jr Again
Do:
    ld a, [$C000]
    call Dispatch
    dw First, Second
Dispatch:
    add a, a
    pop hl
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
Nonsense::
    db $D3, $D3, $D3
