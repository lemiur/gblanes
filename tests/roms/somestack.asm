; Several ways lead to the same code with the stack pointer in ROM.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ldh a, [$FF04]
    ld b, a
    ld sp, Stack.top
    call Routine
    jr Wait
Routine:
    dec b
    jr z, .go
    dec b
    jr nz, .go
    call Routine
.go
    ld hl, Pushed
    push hl
Return::
    ret
Pushed::
    inc c
    jr Wait
Found::
    inc d
Wait:
    jr Wait
SECTION "stack", ROM0[$300]
Stack:
    dw Found, Found, Found
.top
    dw Found, Found
