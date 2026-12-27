; A number of four bits comes back from the RAM of an MBC2, also if it is read at another
; address of the same cell. The address of a jump does not: its two cells only have half of
; each byte.
DEF CART_TYPE EQU $06
DEF CART_RAM EQU 0
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $0A
    ld [$0000], a
    ld a, LOW(Lost)
    ld [$A000], a
    ld a, HIGH(Lost)
    ld [$A001], a
    ; stored and read through pointers that lead to the same four cells
    ldh a, [$FF04]
    ld b, a
    and 3
    add $20
    ld l, a
    ld h, $A4
    ld a, b
    rlca
    and 1
    add $64
    ld [hl], a
    ldh a, [$FF04]
    and 3
    add $20
    ld l, a
    ld h, $BA
    ld a, [hl]
    and $0F
    ld l, a
    ld h, $C2
Number::
    ld [hl], a
    ; an index
    ldh a, [$FF04]
    and 1
    ld [$A010], a
    ld a, [$A210]
    and $0F
    add a
    ld l, a
    ld h, 0
    ld de, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Index::
    jp hl
Table:
    dw First, Second
First:
    jr First
Second:
    ld a, [$A000]
    ld l, a
    ld a, [$A001]
    ld h, a
Address::
    jp hl
SECTION "lost", ROM0[$1234]
Lost:
    jr Lost
