; Like `ownreturn`, but only a guess leads there: the jump goes to one of four places, and one of
; them is no code.
SECTION "nothing", ROM0[$80]
    db $D3
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ldh a, [$FF04]
    and 3
    ld b, a
    add a, $FF
    ld a, 0
    adc a, 0
    ld h, a
    ld a, b
    swap a
    add a, $80
    ld l, a
    jp hl
SECTION "one", ROM0[$190]
    jp Guessed
SECTION "two", ROM0[$1A0]
    jr @
SECTION "three", ROM0[$1B0]
    jr @
SECTION "guessed", ROM0[$1C0]
Wait::
    jr Wait
SECTION "second", ROM0[$1C4]
; Found one pass later than the routine.
Later::
    ld sp, $C102
    ld hl, Again
    push hl
    jp Again
SECTION "again", ROM0[$200]
Again::
    pop de
    dec sp
    dec sp
    push de
    ret
Guessed:
    ld sp, $C102
    call Again
    ldh a, [$FF04]
    and 1
    add a, a
    add a, a
    add a, $C0
    ld l, a
    ld h, 1
    jp hl
