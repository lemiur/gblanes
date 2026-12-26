; A routine pushes where to go on and jumps to a helper. That the helper is a routine
; only turns out later, when the routine has walked it as a part of itself already.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $FFFE
    call Work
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
    dw CallsHelper, Other
CallsHelper:
    ld b, 7
    call Helper
    jr Other
Other:
    jr Other
Work:
    ldh a, [$FF04]
    and a
    jr z, Direct
    ld b, 1
    ld hl, GoesOn
    push hl
    jp Helper
Data:
    db $D3, $D3
GoesOn::
    ld a, b
    cp 2
AfterHelper::
    jr nz, Direct
    ret
Direct:
    ld b, 5
    jp Helper
Helper:
    inc b
    ret
