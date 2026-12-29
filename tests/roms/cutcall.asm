; `Do` is called with 0, 1 and 2 in a cell. In front of the last call stands one of something that does
; not look like code, so nothing is followed behind it. As far as the code is found, there are two
; calls of `Do`, and two targets. That list does not have everything. The one of `Choose` does: every
; value that its index can have is there, whoever calls it.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FF90], a
    xor a
    ld [$C000], a
    call Do
    ld a, 1
    ld [$C000], a
    call Do
    call Choose
    call Last
Again:
    jr Again
Last:
    ldh a, [$FF90]
    ld [$2000], a
Cut::
    call Nonsense
    ld a, 2
    ld [$C000], a
    jp Do
Do:
    ld a, [$C000]
    call Dispatch
    dw First, Second, Fifth
Choose:
    ldh a, [$FF04]
    and 1
    call Dispatch
    dw Third, Fourth
Dispatch:
    add a, a
    pop hl
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
DispatchJump::
    jp hl
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
Third::
    ld b, 3
    ret
Fourth::
    ld b, 4
    ret
Fifth::
    ld b, 5
    ret
SECTION "nonsense", ROMX[$4000], BANK[1]
Nonsense::
    db $D3, $D3, $D3
