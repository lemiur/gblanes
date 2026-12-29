; Like bigrecords, but all numbers that the index can be are known. It is read from RAM, from one of
; four cells, where a loop copied a list. So all routines are known, and that is all of them.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, Order
    ld de, $C030
    ldh a, [$FF04]
    or 1
    ld b, a
Fill:
    ld a, [hl+]
    ld [de], a
    inc e
    dec b
    jr nz, Fill
Again:
    ldh a, [$FF05]
    and 3
    add $30
    ld l, a
    ld h, $C0
    ld a, [hl]
    and 3
    ld l, a
    ld h, 0
    add hl, hl
    add hl, hl
    add hl, hl
    add hl, hl
    ld bc, Records
    add hl, bc
    ld c, [hl]
    inc hl
    ld b, [hl]
    ld hl, Again
    push hl
    push bc
Goes::
    ret

Walks::
    ld a, 1
    ld [$C000], a
    ret
Swims::
    ld a, 2
    ld [$C000], a
    ret
Flies::
    ld a, 3
    ld [$C000], a
    ret
Dives::
    ld a, 5
    ld [$C000], a
    ret

Order:
    db 0, 3, 1, 2
    ds 252, 0
Records:
    dw Walks
    db "land, slow    "
    dw Swims
    db "water, slower "
    dw Walks
    db "land, too     "
    dw Flies
    db "air, fast     "
REPT 50
    dw Walks
    db "land, no name "
ENDR
    dw Dives
    db "water, deep   "
RecordsEnd:
    ; Not even the halves of these are addresses that belong to the table.
    ds $600 - (RecordsEnd - Records), $FD
    dw Wrong
    ds 14, $FD
    dw Wrong
    ds $300, $FD
Wrong::
    ld a, 4
    ld [$C000], a
    ret
