; `Skip` goes on two bytes behind its return address. So two bytes of data stand behind each call of
; it, and after them there has to be code. That is so for the first entry of the table, although the
; data is no instruction. It is not so for the second one.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    call Skip
    db $D3, $FF
Behind::
    ldh a, [$FF04]
    and 1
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
    dw Good, Bad
Good::
    call Skip
    db $D3, $FF
GoodToo::
    ld b, 1
    jr Behind
Bad::
    call Skip
    db 0, 0
    db $D3, $D3, $D3
Skip:
    pop hl
    inc hl
    inc hl
    jp hl
