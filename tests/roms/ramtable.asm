; A jump table that is copied to RAM before it is used. Where the same address
; would be in the ROM file, there is a pointer that has nothing to do with it.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld de, Table
    ld hl, $C100
    ld b, 4
.copy
    ld a, [de]
    ld [hl+], a
    inc de
    dec b
    jr nz, .copy
    ldh a, [$FF04]
    and 1
    add a
    ld e, a
    ld d, 0
    ld hl, $C100
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Table: dw RamA, RamB
RamA:: jr RamA
RamB:: jr RamB
Decoy:: jr Decoy
; $C100 - $4000 = $8100, which is 02:4100.
SECTION "b2", ROMX[$4100], BANK[2]
    dw Decoy
