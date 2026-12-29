; Things that the program handles are records of 32 bytes in two banks, each with the address of its
; routine in it. Which one is next is not completely known: it can be one that was saved, but nothing
; ever saves one. Two of the records are at the same address in different banks, but that says nothing
; about the third one. These are fields of records, not a table that is in one bank only.
INCLUDE "head.inc"
MACRO handle ; the record \1 in bank \2 is next
    ld a, LOW(\1)
    ld [$C010], a
    ld a, HIGH(\1)
    ld [$C011], a
    ld a, \2
    ld [$C012], a
ENDM
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF07], a
    ldh [$FF05], a
    handle First, 2
Again:
    call Chooses
    call Handles
    jr Again
Chooses:
    ldh a, [$FF05]
    or a
    jr nz, .saved
    ldh a, [$FF04]
    bit 0, a
    jr z, .other
    handle First, 2
    ret
.other:
    bit 1, a
    jr z, .last
    handle Second, 3
    ret
.last:
    handle Third, 3
    ret
.saved: ; one from before, but nothing ever stores one there, and the timer is off
    ld a, [$C020]
    ld [$C010], a
    ld a, [$C021]
    ld [$C011], a
    ld a, [$C022]
    ld [$C012], a
    ret
Handles:
    ld a, [$C012]
    ld [$2000], a
    ld a, [$C010]
    ld l, a
    ld a, [$C011]
    ld h, a
    ld de, 12
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Goes::
    jp hl
Digs::
    ld a, 1
    ldh [$FF80], a
    ret
Hums::
    ld a, 2
    ldh [$FF80], a
    ret
Naps::
    ld a, 3
    ldh [$FF80], a
    ret
SECTION "two", ROMX[$5000], BANK[2]
First:
    db "digs a lot  "
    dw Digs
    db "and is not seen  ", 0
    ds 224, $FD
SECTION "three", ROMX[$5000], BANK[3]
Second:
    db "hums a song "
    dw Hums
    db "all day and night", 0
    ds $400 - 32, $FD
Third:
    db "naps by day "
    dw Naps
    db "and at night, too", 0
    ds 192, $FD
