; A table of address+bank entries, a table addressed with 8-bit add/adc, and a
; jump in HRAM whose operand is filled in just before each call.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, $FF80
    ld b, $40
.clear
    xor a
    ld [hl+], a
    dec b
    jr nz, .clear
    ldh a, [$FF04]
    and 1
    call FarTable
    ldh a, [$FF04]
    and 1
    call ByteTable
    ld a, $C3
    ldh [$FF90], a
    ld a, LOW(PatchA)
    ldh [$FF91], a
    ld a, HIGH(PatchA)
    ldh [$FF92], a
    call $FF90
    ld a, LOW(PatchB)
    ldh [$FF91], a
    ld a, HIGH(PatchB)
    ldh [$FF92], a
    call $FF90
.stop::
    jr .stop
FarTable::
    ld e, a
    ld d, 0
    ld hl, Entries
    add hl, de
    add hl, de
    add hl, de
    ld a, [hl+]
    ld e, a
    ld a, [hl+]
    ld d, a
    ld a, [hl]
    ld [$2000], a
    ld h, d
    ld l, e
    jp hl
Entries:
    dw FarOne
    db BANK(FarOne)
    dw FarTwo
    db BANK(FarTwo)
    dw FarUnused
    db BANK(FarUnused)
ByteTable::
    add a
    add LOW(Near)
    ld l, a
    ld a, 0
    adc HIGH(Near)
    ld h, a
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Near: dw NearA, NearB, NearUnused
NearA:: ld b, 1
    ret
NearB:: ld b, 2
    ret
NearUnused:: ld b, 3
    ret
PatchA:: ld c, 1
    ret
PatchB:: ld c, 2
    ret
SECTION "b2", ROMX[$4100], BANK[2]
FarOne:: ld d, 1
    ret
SECTION "b3", ROMX[$4200], BANK[3]
FarTwo:: ld d, 2
    ret
FarUnused:: ld d, 3
    ret
