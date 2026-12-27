; Bank 0 at $4000. A 0 selects bank 1 there. But on a cartridge with four banks only the lower
; two bits of a number count in the end, so $04 is no 0 and still selects bank 0.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [$2000], a
    call First
    ld a, $04
    ld [$2000], a
; This is `Mirrored`, where bank 0 is seen a second time.
Second::
    call Mirrored + $4000
Wait::
    jr Wait
SECTION "mirrored", ROM0[$200]
Mirrored::
    ld a, 1
    ldh [$FF80], a
    jr .on
    ds 5
.on
    ld a, 2
    ldh [$FF81], a
    ret
SECTION "first", ROMX[$4000], BANK[1]
First::
    ld a, 3
    ldh [$FF82], a
    ret
; The same address in bank 1, behind the first instruction of `Mirrored`.
SECTION "wrong", ROMX[$4202], BANK[1]
Wrong::
    ld a, 5
    ldh [$FF80], a
    ret
SECTION "last", ROMX[$4000], BANK[3]
    db 3
