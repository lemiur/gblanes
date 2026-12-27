; A jump reads one of two tables. The index is always 2: the handler takes it from two cells that
; hold the same whenever it can run. But each of them has so many values that they cannot all be
; tried together, and what is seen says nothing about where the tables start. The first entry of
; all points right behind them. They end there, although the bytes of that code would do as
; entries.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "main", ROM0[$150]
DEF wOne EQU $C000
DEF wTwo EQU $C010
Start:
    di
    ld sp, $DFFF
    xor a
    ld [wOne], a
    ld [wTwo], a
    ld a, 1
    ldh [$FFFF], a
Again:
FOR N, 34
    di
    ld a, N / 2 * 7 + (N & 1) * 3
    ld [wOne], a
    ld [wTwo], a
    ei
    nop
    nop
ENDR
    jp Again
Handler:
    push af
    push bc
    push de
    push hl
    call Choose
    pop hl
    pop de
    pop bc
    pop af
    reti
Choose:
    ldh a, [$FF04]
    rrca
    ld a, 2
    jr c, Known
    ld a, [wTwo]
    ld b, a
    ld a, [wOne]
    sub b
    add a, 2
Known:
    ld b, a
    ldh a, [$FF44]
    rrca
    ld hl, TableA
    jr c, Go
    ld hl, TableB
Go:
    ld a, b
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl

SECTION "tables", ROM0[$1000]
TableA:
    dw A0, A1, A2, A3
TableB:
    dw B0, B1, B2, B3
A0::
    dec c
    inc c
    dec c
    inc c
    ret
B0::
    ld c, 1
    ret
A1::
    ld b, 2
    ret
B1::
    ld c, 2
    ret
A2::
    ld b, 3
    ret
B2::
    ld c, 3
    ret
A3::
    ld b, 4
    ret
B3::
    ld c, 4
    ret

; What the bytes of A0 would point to. This is data.
SECTION "never", ROM0[$C0D]
Never::
    db $16, $09, $C9
SECTION "rest", ROM0[$2000]
    ds $2000, $D3
