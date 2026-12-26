; Two tables that nothing limits, each followed directly by code. The bytes of that
; code would pass for more addresses, but it is called from elsewhere.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    call AfterNear
    call AfterFar
    ldh a, [$FF04]
    call NearTable
    ldh a, [$FF04]
    call FarTable
.stop
    jr .stop
NearTable:
    ld l, a
    ld h, 0
    add hl, hl
    ld de, Near
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Near: dw N1, N2, N3
AfterNear::
    nop
    ld bc, Wrong1
    nop
    ld bc, Wrong2
    ret
FarTable:
    and $7F
    add a
    add a
    ld e, a
    ld d, 0
    ld hl, Far
    add hl, de
    ld a, [hl+]
    ld [$2000], a
    inc hl
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Far:
    db BANK(F1), 0
    dw F1
    db BANK(F2), 0
    dw F2
    db BANK(F3), 0
    dw F3
AfterFar::
    ld [bc], a
    nop
    nop
    ld b, d
    ld [bc], a
    nop
    db $10, $42 ; stop
    ret
N1:: ld b, 1
    ret
N2:: ld b, 2
    ret
N3:: ld b, 3
    ret
Wrong1:: ld c, 1
    ret
Wrong2:: ld c, 2
    ret
SECTION "b2", ROMX[$4100], BANK[2]
F1:: ld d, 1
    ret
F2:: ld d, 2
    ret
SECTION "b2wrong", ROMX[$4200], BANK[2]
Wrong3:: ld e, 1
    ret
SECTION "b2wrong2", ROMX[$4210], BANK[2]
Wrong4:: ld e, 2
    ret
SECTION "b3", ROMX[$4300], BANK[3]
F3:: ld d, 3
    ret
