; The stack is in RAM or in ROM, and what is pushed is only there in one of the two cases.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld hl, Pushed
    ld sp, $DFFF
    ldh a, [$FF04]
    and 1
    jr z, Return
    ld sp, Stack.top
Return::
    push hl
AfterPush::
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
    dw Found
.top
