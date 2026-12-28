; A jump through a table in ROM to code in bank 2, right after a call that selects that bank again.
; There the number is read twice from a register of the timer, which is off. So nothing is known
; about the bank after the call, and there are too many ways to try them all. But before the call,
; only one bank was ever selected, also where the loop goes back to the start of the routine. The
; same addresses hold code in the other banks, too. Two indices of the table are known. That there
; are others cannot be seen, because the address where they are stored comes from the timer.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU 0
INCLUDE "cart.inc"

SECTION "main", ROM0[$150]
Start:
    di
    ld sp, $CFFF
    ld a, BANK(MoveUp)
    ld [$2000], a
    call Main
Main:
    xor a
    ld [$C000], a
    inc a
    ld [$C001], a
    ld a, $C0
    ldh [$FF05], a
    ldh a, [$FF05]
    ld h, a
    xor a
    ldh [$FF05], a
    ldh a, [$FF05]
    ld l, a
    ldh a, [$FF00]
    ld [hl], a
    call Wait
    ldh a, [$FF00]
    bit 7, a
    jr z, Main
    and $01
    ld l, a
    ld h, $C0
    ld a, [hl]
    and $03
    add a, a
    ld e, a
    ld d, $00
    ld hl, Moves
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
.move
    jp hl
Moves:
    dw MoveUp, MoveDown, MoveLeft, MoveRight

Wait:
    ld a, BANK(MoveUp)
    ldh [$FF05], a
    ldh a, [$FF05]
    ld b, a
    ldh a, [$FF05]
    and b
    ld [$2000], a
    ret

MACRO Move
    ld a, [$C010 + \1]
    \2 a
    ld [$C010 + \1], a
    jp Main
ENDM

SECTION "moves", ROMX[$4010], BANK[2]
MoveUp:
    Move 0, inc
MoveDown:
    Move 0, dec
MoveLeft:
    Move 1, dec
MoveRight:
    Move 1, inc

; The same places in the other banks.
SECTION "others", ROMX[$4010], BANK[1]
    Move 2, inc
    Move 2, dec
    Move 3, dec
    Move 3, inc
SECTION "more", ROMX[$4010], BANK[3]
    Move 4, inc
    Move 4, dec
    Move 5, dec
    Move 5, inc
