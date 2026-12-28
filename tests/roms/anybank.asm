; An address from a loop that can go on for any time, and a bank from a register of the hardware.
; Each place in each bank could be code: that makes hundreds of targets, and one of them is right.
; `Known` is called with its bank selected, so that this is one of them says something. Nothing
; speaks for any of the others.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FF05], a
    ld [$2000], a
    call Known
    call Choose
    jr Start
Choose:
    ld hl, Known - 1
.more
    inc hl
    ldh a, [$FF04]
    and a
    jr nz, .more
    call Restore
Blind::
    jp hl
Restore:
    ldh a, [$FF05]
    and 3
    ld [$2000], a
    ret
MACRO filled
SECTION "code\1", ROMX[$4000], BANK[\1]
    ds $3C00, $3C
\2::
    ds $3FF, $3C
    ret
ENDM
    filled 1, Known
    filled 2, WrongTwo
    filled 3, WrongThree
