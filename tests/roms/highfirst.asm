; A jump table with the high byte of each address first. The index comes from
; data that is not known completely, so the table has to be read on.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
.loop
    ldh a, [$FF04]
    ld e, a
    ld d, 0
    ld hl, $C100
    add hl, de
    ld a, [hl]          ; nothing has been written there
    add a
    ld c, a
    ld b, 0
    ld hl, Table
    add hl, bc
    ld a, [hl+]
    ld l, [hl]
    ld h, a
    jp hl
Table:
    db HIGH(One), LOW(One), HIGH(Two), LOW(Two), HIGH(Three), LOW(Three), HIGH(Four), LOW(Four)
    db $FF, $FF
SECTION "one", ROM0[$320]
One:: jp Start
SECTION "two", ROM0[$340]
Two:: jp Start
; The high byte of the next address and the low byte of this one.
SECTION "mixed", ROM0[$440]
Mixed:: jp Start
SECTION "three", ROM0[$460]
Three:: jp Start
SECTION "four", ROM0[$480]
Four:: jp Start
