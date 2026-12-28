; The last byte of a routine in RAM is changed by code that is only reached if this routine
; returns. So it is a guess as long as the byte is not certain, but it is real: the store counts.
; The same for a routine whose last byte only code behind a jump table changes, which is found
; later.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, First
    ld de, $C000
    call Copy
    ld hl, Second
    ld de, $C100
    call Copy
Again:
    call $C000
AfterFirst::
    ld a, $C9                   ; what this register gives back is not known
    ldh [$FF05], a
    ldh a, [$FF05]
StoreFirst::
    ld [$C007], a
    ldh a, [$FF04]
    and 1
    add a, a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    call Jump
    call $C100
AfterSecond::
    ldh [$FF80], a
    jr Again
Copy:
    ld c, 8
.next
    ld a, [hl+]
    ld [de], a
    inc de
    dec c
    jr nz, .next
    ret
Jump:
    jp hl
Table:
    dw One, Two
One::
    ret
Two::
    ld a, $C9
    ldh [$FF05], a
    ldh a, [$FF05]
StoreSecond::
    ld [$C107], a
    ret
First:
    ld a, 1
    ld b, 1
    ld c, 1
    inc a
    ret
Second:
    ld a, 2
    ld b, 2
    ld c, 2
    inc a
    ret
