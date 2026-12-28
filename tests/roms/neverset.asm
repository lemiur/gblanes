; Something that is never set counts the rounds of these loops, so it is not known what they start to
; count from. That does not keep a pointer from moving on.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, Table
Again::
    ld a, [$C0F0]
    inc a
    ld [$C0F0], a
    cp 9
    jp nc, Copy
    ld e, [hl]
    inc hl
    ld d, [hl]
    inc hl
    push de
JumpByTable::
    ret
Second::
    inc c
Copy:
    ld hl, $C200
Next:
    ld a, [$C0F1]
    dec a
    ld [$C0F1], a
    jr z, Copied
    ld a, c
Stored::
    ld [hl+], a
    jr Next
Copied:
    jr Copied
SECTION "table", ROM0[$300]
Table:
    dw Again, Second
    ds 4, $D3
