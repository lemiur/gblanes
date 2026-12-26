; The handler is in a bank that is always selected while the program waits for it. But the
; bank is calculated in a way that hides this: x * (x + 1) is always even. In the other bank
; there is something else at this address, and it would lose a register.
DEF CART_TYPE EQU 1
DEF CART_RAM EQU 0
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ld [$2000], a
    ldh [$FFFF], a
    ei
    ldh a, [$FF04]
    and 7
    ld c, a
    inc a
    ldh [$FF92], a
    ld d, 0
    ld a, c
    and a
    jr z, .done
.multiply
    ldh a, [$FF92]
    add d
    ld d, a
    dec c
    jr nz, .multiply
.done
    ld a, d
    and 1
    inc a
    ld [$2000], a
    xor a
    ldh [$FF90], a
    ld b, 7
.wait
    ldh a, [$FF90]
    and a
    jr z, .wait
    ld a, b
    cp 7
Lost::
    jr nz, Never
Forever:
    jr Forever
Never::
    jr Never
SECTION "bank1", ROMX[$4000], BANK[1]
Handler:
    push af
    ldh a, [$FF92]
    ldh [$FF92], a
    ld a, 1
    ldh [$FF90], a
    pop af
    reti
SECTION "bank2", ROMX[$4000], BANK[2]
    inc b
    reti
