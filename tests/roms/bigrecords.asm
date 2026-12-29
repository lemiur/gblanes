; A long table of records that are 16 bytes long and start with the address of a routine. Nothing limits
; the index: it is that of the timer, which is off. The factor in the address says how long a record
; is, so the bytes in between are no addresses, and neither is what follows behind the table, however
; much it looks like that.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF05]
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
    call Helper
    jr Again
; Go to BC. The table is only known from the caller.
Helper:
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
    ds $630 - (RecordsEnd - Records), $FD
    dw Wrong
    ds 14, $FD
    dw Wrong
    ds $300, $FD
Wrong::
    ld a, 4
    ld [$C000], a
    ret
