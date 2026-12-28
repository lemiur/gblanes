; Two pieces of code in RAM. The first one can be replaced by a byte from the link cable, so what
; comes after it is a guess. That calls the second one, which changes its own first byte. With
; two instructions to choose from the analyzer does not follow a guess any further, and without
; the second one nothing stores the other byte.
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
Again:
    ldh a, [$FF0F]
    and 8
    jr z, Quiet
    ldh a, [$FF01]
    ld [$C000], a
Quiet:
    call $C000
    jr Again
After::
    call $C000 + Second - Code
    ret
Change::
    ld a, $04                   ; `inc b`
    ld [$C000 + Second - Code], a
    ret
Code:
    ld a, 1
    jp After
Second:
    ld a, b
    call Change
    ret
CodeEnd:
