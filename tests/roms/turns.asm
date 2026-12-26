; What a loop has read in this round and what it kept from the round before are two
; different readings by one instruction. So are those of two calls.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld b, 0
    ld d, 0
    ld e, 0
Loop:
    ; the old choice is kept in d, a new one is made in e
    ld a, e
    and 1
    ld d, a
    ldh a, [$FF04]
    ld e, a
    ldh a, [$FF44]
    cp $90
    jr nz, Loop
    ld a, e
    and 1
    add d
    add d
    add a
    ld l, a
    ld h, HIGH(Table)
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Jump::
    jp hl
Second:
    call Choice
    ld b, a
    call Choice
    add b
    add b
    add a
    ld l, a
    ld h, HIGH(Calls)
    ld a, [hl+]
    ld h, [hl]
    ld l, a
JumpByCalls::
    jp hl
; Has two ends, so that its result is not simply filled in.
Choice:
    ldh a, [$FF04]
    rrca
    jr c, .odd
    xor a
    ret
.odd
    ld a, 1
    ret
SECTION "table", ROM0[$300]
Table: dw T0, T1, T2, T3
T0:: jp Second
T1:: nop
    jp Second
T2:: nop
    jp Second
T3:: nop
    jp Second
SECTION "calls", ROM0[$400]
Calls: dw C0, C1, C2, C3
C0:: jr C0
C1:: jr C1
C2:: jr C2
C3:: jr C3
