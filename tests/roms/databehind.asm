; Calls with data behind them. `rst $08` calls a routine in another bank: its address and bank
; follow, and the helper goes on behind them. It returns by way of `Back`, so the push and the
; return are far apart.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
INCLUDE "cart.inc"
; The bank that is selected.
DEF hBank EQU $FFA5
SECTION "far", ROM0[$08]
    jp Far
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [hBank], a
    ld [$2000], a
Again:
    ld b, 0
    rst $08
    dw Second
    db 2
AfterSecond::
    ld a, b
    cp 1
IsOne::
    jr nz, Again
    rst $08
    dw Third
    db 3
AfterThird::
    ld a, b
    cp 2
IsTwo::
    jr nz, Again
    ld a, 3
    ldh [hBank], a
    ld [$2000], a
    call Fourth
    ld hl, $C000
    call Chosen
    dw Zero, One
Zero:
    inc [hl]
    jr Again
One:
    dec [hl]
    jr Again
Far:
    pop de
    ld a, [de]
    inc de
    ld l, a
    ld a, [de]
    inc de
    ld h, a
    ldh a, [hBank]
    ld c, a
    ld a, [de]
    inc de
    push de
    push bc
    ldh [hBank], a
    ld [$2000], a
    ld de, Back
    push de
    push hl
    ret
Back:
    pop de
    ld a, e
    ldh [hBank], a
    ld [$2000], a
    ret
; Puts an entry of the table behind the call in the place of its own return address.
Chosen:
    push hl
    push de
    ldh a, [$FF04]
    and 1
    ld hl, sp + 4
    ld e, [hl]
    inc hl
    ld d, [hl]
    add a, a
    ld l, a
    ld h, 0
    add hl, de
    ld e, [hl]
    inc hl
    ld d, [hl]
    ld hl, sp + 4
    ld [hl], e
    inc hl
    ld [hl], d
    pop de
    pop hl
    ret
SECTION "second", ROMX[$4000], BANK[2]
Second:
    ld b, 1
    ret
SECTION "odd", ROMX[$40E3], BANK[2]
Odd:
    ld b, 5
    ret
SECTION "third", ROMX[$4100], BANK[3]
Third:
    rst $08
    dw Second
    db 2
Nested::
    inc b
    ret
; What the helper selects again is only known to the caller of this one. And the data behind the
; second call starts with a byte that is no instruction.
Fourth:
    rst $08
    dw Second
    db 2
Banked::
    rst $08
    dw Odd
    db 2
AfterOdd::
    ld a, b
    ld [$C001], a
    ret
