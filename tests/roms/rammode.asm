; An MBC1 only selects RAM banks in its second mode. In the first one the same cells stay
; in place, whatever is written to the register.
DEF CART_TYPE EQU $03
DEF CART_RAM EQU 3
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $0A
    ld [$0000], a
    ld a, 5
    ld [$A000], a
    ld a, 1
    ld [$4000], a
    ld a, [$A000]
    cp 5
SameCell::
    jr nz, Never
    ld a, 1
    ld [$6000], a
    ld a, 6
    ld [$A000], a
    xor a
    ld [$6000], a
    ld a, [$A000]
    cp 5
BankZero::
    jr nz, Never
    ; switched off, it cannot be read
    xor a
    ld [$0000], a
    ld a, [$A000]
    cp 5
    jr z, Readable
SwitchedOff::
    nop
Readable::
    jr Readable
Never::
    jr Never
