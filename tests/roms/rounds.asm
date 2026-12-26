; Loops that end for certain, though not simply after a number of rounds.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [$C100], a
    call Search
    ld a, 2
    ld [$C100], a
    call Search
    call Rows
    call Page
    call Text
.stop
    jr .stop
; Looks for two bytes in a table. Only one of the two ways back checks for the end,
; but the first byte that is looked for is never $FF.
Search::
    ld hl, Table
.next
    ld a, [$C100]
    ld b, a
    ld a, [hl+]
    cp b
    jr z, .second
    cp $FF
    ret z
    inc hl
    inc hl
    jr .next
.second
    ldh a, [$FF04]
    ld b, a
    ld a, [hl+]
    cp b
    ret z
    inc hl
    jr .next
Table::
    db 0, 1, 7
    db 1, 2, 7
    db 2, 3, 7
    db 0, 4, 7
    db $FF
; Three rows of four bytes, sixteen apart. The outer counter is only tested after
; the inner loop.
Rows::
    ld hl, $C200
    ld c, 3
.row
    ld b, 4
.byte
    ld [hl], $55
    inc hl
    dec b
    jr nz, .byte
    ld de, 12
    add hl, de
    dec c
    jr nz, .row
    ret
; Every other byte, but only the low byte moves, and the two steps are different.
Page::
    ld hl, $C301
.next
    ld [hl], $66
    inc l
    inc l
    ld [hl], $67
    inc l
    ld a, l
    cp $0D
    jr nz, .next
    ret
; Until a zero in RAM: nobody knows where that is.
Text::
    ld hl, $C400
.next
    ld a, [hl+]
    or a
    jr nz, .next
    ret
