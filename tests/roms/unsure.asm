; What was copied to RAM is never executed, because a byte that the analyzer does not know is
; stored there first. So the jump that it would make is a guess. It leads into the last byte in
; front of `One`, and that says nothing against the entries of a jump table, although nothing
; limits its index.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, Code
    ld de, $C000
    ld c, CodeEnd - Code
Copy:
    ld a, [hl+]
    ld [de], a
    inc de
    dec c
    jr nz, Copy
    ld a, $C9                   ; `ret`
    ldh [$FF01], a
    ldh a, [$FF01]
    ld [$C000], a
Again:
    ld a, [$C100]
    add a, a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    call Jump
    call $C000
    jr Again
Jump:
    jp hl
Table:
    dw One, Two, Three
    ds 2, $FF
    db $01                      ; `ld bc, $013E`, over the start of `One`
One::
    ld a, 1
    ld [$C100], a
    ret
Two::
    ld a, 2
    ld [$C100], a
    ret
Three::
    ld a, [$C100]
    and 1
    ld [$C100], a
    ret
Code:
    jp One - 1
CodeEnd:
