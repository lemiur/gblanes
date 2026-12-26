; One jump that uses two tables. Which one is only known where paths meet.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
.loop
    ldh a, [$FF04]
    ld b, a
    ld hl, TableA
    ldh a, [$FF05]
    and 1
    jr z, .go
    ld hl, TableB
.go
    ld a, b
    dec a
    sla a
    ld c, a
    ld b, 0
    add hl, bc
    ld c, [hl]
    inc hl
    ld b, [hl]
    ld l, c
    ld h, b
    jp hl
TableA: dw A1, A2, A3, A4, A5
TableB: dw B1, B2, B3, B4, B5
A1:: jp Start
A2:: jp Start
A3:: jp Start
A4:: jp Start
A5:: jp Start
B1:: jp Start
B2:: jp Start
B3:: jp Start
B4:: jp Start
B5:: jp Start
