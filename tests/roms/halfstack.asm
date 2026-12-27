; On a cartridge with an MBC2. For all that is known, the stack could be anywhere at one place, also
; in the RAM of the cartridge. No program could return with half of an address, so what is pushed
; there is still whole.
DEF CART_TYPE EQU 6
DEF CART_RAM EQU 0
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    xor a
    ld [$C100], a
Again:
    ld sp, $CFFF
    push af
    ; Two readings of the timer right after each other are never that far apart, but who knows.
    ldh a, [$FF04]
    ld b, a
    ldh a, [$FF04]
    sub b
    cp 100
    jr c, Usual
    and $1F
    add $A0
    ld h, a
    ld l, $80
    ld sp, hl
Usual:
    pop de
    ld a, [$C100]
    xor 2
    ld [$C100], a
    add LOW(Table)
    ld l, a
    ld h, HIGH(Table)
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    push hl
JumpByTable::
    ret
SECTION "table", ROM0[$200]
Table:
    dw First, Second
First::
    ld b, 1
    jp Again
Second::
    ld b, 2
    jp Again
