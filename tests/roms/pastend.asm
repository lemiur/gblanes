; A routine in RAM, and a store whose address comes from a table. Nothing tells where the table
; ends, and behind it there are bytes that would also pass for the address of the routine.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, Stub
    ld de, $FF80
    ld b, Stub.end - Stub
.copy
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, .copy
Again:
; It is 0 in fact, but that cannot be told from the program: the timer could have moved on.
    ldh [$FF04], a
    ldh a, [$FF04]
    and 7
    ld [$C200], a
    call Mark
    call $FF80
AfterStub::
    ld [$C100], a
    jr Again
; Store 5 at entry [$C200] of the table.
Mark:
    ld a, [$C200]
    and 7
    add a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Store::
    ld [hl], 5
    ret
Stub:
    ld a, 3
    ret
.end
Table:
    dw $C300, $C310
Behind:
    dw $FF80, $0014, $FF81, $E123, $0000, $001E
