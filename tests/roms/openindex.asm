; Three routines that jump through a table. Nothing limits the index, because it is that of the timer,
; which is off. The first table ends where the code starts that it leads to, and all that it can
; lead to is in it. So the routine has no way out that is not known: every one of them leaves 1 in B.
; The second one can also jump to an address that nobody can work out, and that leaves 2. The table
; of the third one has a slot without code in the middle, so it is not known what else is wrong with it.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF07], a
    ldh [$FF05], a
Again:
    call Whole
AfterWhole::
    ld a, b
    ldh [$FF80], a
    call Missing
AfterMissing::
    ld a, b
    ldh [$FF81], a
    call Gap
AfterGap::
    ld a, b
    ldh [$FF82], a
    jr Again

Whole::
    ldh a, [$FF05]
    add a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
JumpsWhole::
    jp hl
Table:
    dw First, Second, Third
First:
    ld b, 1
    ret
Second:
    ld b, 1
    ld c, 2
    ret
Third:
    ld b, 1
    ld c, 3
    ret

Gap::
    ldh a, [$FF05]
    add a
    ld e, a
    ld d, 0
    ld hl, TableGap
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
JumpsGap::
    jp hl
TableGap:
    dw Sixth, 0, Seventh
Sixth:
    ld b, 1
    ret
Seventh:
    ld b, 1
    ld c, 7
    ret

Missing::
    ldh a, [$FF05]
    add a
    ld e, a
    ld d, 0
    ld hl, TableToo
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ldh a, [$FF04]
    and 1
    jr z, JumpsMissing
    ldh a, [$FF05]
    add LOW(Hidden)
    ld l, a
    ldh a, [$FF05]
    add HIGH(Hidden)
    ld h, a
JumpsMissing::
    jp hl
TableToo:
    dw Fourth, Fifth
Fourth:
    ld b, 1
    ret
Fifth:
    ld b, 1
    ld c, 5
    ret
    ds 3, $D3
Hidden:
    ld b, 2
    ret
