; The index of a table comes from a cell, in more ways than can be tried. All the code that is found
; stores only 0 there. What stores the other values is behind a jump that cannot be solved: its
; address depends on two registers of the timer, which are 0 when the program reads them. So what
; is known to be stored is no reason to leave out what the mask lets through.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $01, $01, $00
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF07], a
    ldh [$FF05], a
    ld [$C000], a
FOR N, 14
    ld [$C010 + N], a
ENDR
Again:
    call Pick
    ldh a, [$FF05]
    ld l, a
    ldh [$FF04], a
    ldh a, [$FF04]
    add a, HIGH(Hidden)
    ld h, a
    jp hl
Pick:
    ld a, [$C000]
FOR N, 14
    ld c, a
    ldh a, [$FF44]
    bit 0, a
    jr z, .without\@
    ld a, [$C010 + N]
    add a, c
    jr .next\@
.without\@
    ld a, c
.next\@
ENDR
    and 3
    add a, a
    ld c, a
    ld b, 0
    ld hl, Table
    add hl, bc
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Table:
    dw First, Other, Third, Fourth
    ds 4, $D3
First::
    ld c, 1
    ret
    ds 4, $D3
Other::
    ld c, 2
    ret
    ds 4, $D3
Third::
    ld c, 3
    ret
    ds 4, $D3
Fourth::
    ld c, 4
    ret
SECTION "hidden", ROM0[$1100]
Hidden:
    ld a, [$C000]
    inc a
    and 3
    ld [$C000], a
    jp Again
