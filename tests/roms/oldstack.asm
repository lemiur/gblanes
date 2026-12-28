; The second routine is entered with a different stack pointer each time. So what lies on its stack
; has no address, but the program has put it there itself, before the first routine ran.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFF0
    ld hl, Second
    push hl
    ld hl, First
    push hl
    ret
First::
    pop de
    ld hl, First
    push hl
    push de
Return::
    ret
    db $D3
Second::
    pop de
    push de
    ld hl, sp + 0
    ld a, LOW(Second)
    ld [hl+], a
    ld a, HIGH(Second)
    ld [hl], a
    ret
