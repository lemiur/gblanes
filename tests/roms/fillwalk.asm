; The routine at $38 takes its return address from the stack, so it is walked inside each caller, and
; as it has a computed jump of its own, each copy of it needs a pass. $FF is `rst $38`, but also the
; byte that fills unused space. The table has an entry too many, which leads to a few bytes of data
; with such space behind them. A walk through that space would need a pass for each byte.
INCLUDE "head.inc"
SECTION "rst38", ROM0[$38]
    jp Takes
SECTION "takes", ROM0[$60]
Takes:
    ldh a, [$FF05]
    and 1
    add a, a
    ld e, a
    ld d, 0
    ld hl, Inner
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    call Goes
    pop hl
    inc b
    push hl
    ret
Inner:
    dw Plain, Other
Other::
    ld b, 3
    ret
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    rst $38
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
    dw Calls, Plain, Data
Calls::
    rst $38
    ld b, 1
    ret
Plain::
    ld b, 2
    ret
SECTION "data", ROM0[$300]
Data::
REPT 5
    db 4, 12, 20, 28
ENDR
Unused::
    ds 400, $FF
    db $D3, $D3
