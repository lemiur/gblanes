; A loop calls one small routine after the other, until a timer says that it is enough. The jump is
; inside the loop that moves its pointer, so it really goes to what every round gives, and none of
; that is a guess. There are more rounds than the search follows.
INCLUDE "head.inc"

SECTION "main", ROM0[$150]

Start:
    ld sp, $DFF0
    ld hl, Routines
Next:
    push hl
    ld bc, Behind
    push bc
Go:
    jp hl
Behind:
    pop hl
    inc hl
    inc hl
    ldh a, [$FF04]
    ld b, a
    ldh a, [$FF05]
    cp b
    jr nz, Next
Stay:
    jr Stay

SECTION "routines", ROM0[$300]
Routines:
    REPT 2000
    inc c
    ret
    ENDR
