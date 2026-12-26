; A jump table behind a check of both bounds. The values come from memory, where a
; loop stored something unknown.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
    ld hl, $C000
.fill
    ldh a, [$FF04]
    ld [hl+], a
    ld a, h
    cp $C1
    jr nz, .fill
    ld hl, $C000
.each
    ld a, [hl+]
    push hl
    call Check
    pop hl
    ld a, l
    or a
    jr nz, .each
    ldh a, [$FF05]
    ld l, a
    ld h, $C0
    ld a, [hl]
    call Check
.stop
    jr .stop
Check::
    cp $90
    ret c
    cp $93
    ret nc
    push hl
    sub $90
    add a
    ld c, a
    ld b, 0
    ld hl, Table
    add hl, bc
    pop bc
Entry::
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
One:: ld d, 1
    ret
Two:: ld d, 2
    ret
Three:: ld d, 3
    ret
Table:: dw One, Two, Three
; Not part of the table, although it would do.
    dw Wrong
Wrong:: ld d, 4
    ret
