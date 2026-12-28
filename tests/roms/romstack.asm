; The stack pointer is in ROM. What is pushed there is lost, and what is taken from there is data.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ; Reading a table like this is fast and common.
    ld sp, Table
    pop de
    pop bc
    ld a, d
    add a, c
    cp $12 + $78
TableIsRead::
    jr nz, Never
    ; The return address that is found there happens to be the right one.
    ld sp, RightStack.top
    call Copy
AfterRight::
    ld a, b
    cp $42
    jr z, Never
NotCopied::
    cp HIGH($99AA)
WhatIsThere::
    jr nz, Never
    ; This time it is another one. Nothing goes on behind the call.
    ld sp, OtherStack.top
    call Copy
    jr Never
Elsewhere::
    ld a, b
    cp HIGH($77AA)
WhatIsThereNow::
    jr nz, Never
    ; A row of routines, one of them several times: so the stack pointer has several values.
    ld sp, Row.top
    call Count
    jr Never
BehindTheRow::
    ld a, c
Wait:
    jr Wait
Never::
    jr Wait
    ds 4, $D3
Copy::
    ld a, $42
    push af
    pop bc
    ret
Count::
    inc c
    ret
SECTION "data", ROM0[$300]
Table:
    dw $1234, $5678
RightStack:
    dw $99AA, AfterRight
.top
OtherStack:
    dw $77AA, Elsewhere
.top
Row:
    dw Count
.top
    dw Count, BehindTheRow
