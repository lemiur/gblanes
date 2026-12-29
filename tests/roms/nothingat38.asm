; At $38 there are only zeros, so `rst $38` would run into the handler at $40. Nobody does that, so $FF is
; never code here. The table has an entry too many. It leads to data that looks like code for a while,
; also behind such a byte. All that shows what it is are the bytes $FF. That there is a handler at $40
; is only known after that data was walked.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    reti
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF05]
    add a, a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    call Goes
    jr Again
Goes::
    jp hl
Table:
    dw Plain, Other, Data
Plain::
    ld b, 2
    ld a, 1
    ldh [$FFFF], a
    ei
    ret
Other::
    ld b, 3
    ret
SECTION "data", ROM0[$300]
Data::
REPT 5
    db 4, 12, 20, 28
ENDR
    db $FF
Behind::
    db 5, 13, 21, 29, $C9
