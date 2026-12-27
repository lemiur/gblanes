; What a jump table is read with changes between the two times that a call returns. See comeback.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
Again:
    call Second
    call First
    jr Again
First:
    xor a
    ldh [$FF80], a
    ld hl, FirstMark
    call Mark
    ldh a, [$FF80]
    add a, a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Table:
    dw FirstTime, SecondTime
FirstTime::
    ld a, 1
    ldh [$FF80], a
    ld d, 1
    ld hl, FirstMark
    call GoBack
    ret
SecondTime::
    ret
Second:
    ld hl, SecondMark
    call Mark
    ld a, l
    or a
    ret nz
    ld d, 2
    ld hl, SecondMark
    call GoBack
    ret
Mark:
    pop bc
    ld a, c
    ld [hl+], a
    ld a, b
    ld [hl+], a
    ld d, h
    ld e, l
    ld hl, sp + 0
    ld a, l
    ld [de], a
    inc de
    ld a, h
    ld [de], a
    push bc
    ld l, 0
    ret
GoBack:
    ld a, [hl+]
    ld c, a
    ld a, [hl+]
    ld b, a
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld sp, hl
    push bc
    ld l, d
    ret
SECTION "marks", WRAM0[$C100]
FirstMark:
    ds 4
SecondMark:
    ds 4
