; The stack is in the RAM of an MBC2, which keeps half of each byte.
DEF CART_TYPE EQU 6
DEF CART_RAM EQU 0
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld a, $0A
    ld [$0000], a
    ld sp, $A180
    call Copy
    ld a, b
    cp $42
    jr nz, Lower
Whole::
Lower:
    ld a, b
    and $0F
    cp $02
LowerHalf::
    jr nz, Never
Wait:
    jr Wait
Never::
    jr Wait
    ds 4, $D3
Copy::
    ld a, $42
    push af
    pop bc
    ret
