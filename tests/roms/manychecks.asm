; The index of a table is checked first, and many other things after that. The first check
; still counts at the jump.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Pick
    jr Again
Pick:
    ldh a, [$FF04]
    cp 2
    ret nc
    ld b, a
REPT 30
    ldh a, [$FF04]
    cp $80
    ret z
ENDR
    ld a, b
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
    dw First, Second, Never, Never
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
Never::
    ld b, 3
    ret
