; Copies a routine into HRAM with a loop, then calls it there. Also clears RAM
; and copies data through a shared helper with known arguments.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $FFFE
    ld hl, $DFFF
    ld bc, $2000
.clear::
    xor a
    ld [hl-], a
    dec bc
    ld a, b
    or c
    jr nz, .clear
    ld c, $80
    ld b, DmaEnd - Dma
    ld hl, Dma
.copy::
    ld a, [hl+]
    ldh [c], a
    inc c
    dec b
    jr nz, .copy
    call $FF80
    ld hl, Data
    ld de, $C100
    ld bc, 3
    call CopyData
    ld a, [$C102]
    ld [$C200], a
    ld a, [$C050]
    ld [$C201], a
.stop::
    jr .stop
CopyData::
    ld a, [hl+]
    ld [de], a
    inc de
    dec bc
    ld a, b
    or c
    jr nz, CopyData
    ret
Data: db $11, $22, $33
Dma::
    ld a, $C1
    ldh [$FF46], a
    ld a, $28
.wait
    dec a
    jr nz, .wait
    ret
DmaEnd:
