; `rst $38` calls a routine here. It is also the byte that fills unused space, so code that
; starts with it can look like nothing. Two in a row are never code.
SECTION "rst38", ROM0[$38]
    push af
    ld a, 1
    ldh [$FF90], a
    pop af
    ret
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    rst $38
Again:
    ldh a, [$FF04]
    and 3
    add a, a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    call Go
    jr Again
Go:
    jp hl
Table:
    dw Calls, Plain, Unused, Unused
Calls::
    rst $38
    ld b, 1
    ret
Plain::
    ld b, 2
    ret
SECTION "unused", ROM0[$200]
Unused::
    db $FF, $FF, $3E, $01, $C9
