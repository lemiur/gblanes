; The stack pointer is in ROM, on a list of 16000 addresses. Each `ret` goes to the next one, and
; all but the last are the same routine, which counts them.
INCLUDE "head.inc"
DEF BELOW EQU $3E00 / 2 ; words from $0200 to $3FFF
DEF ABOVE EQU $3F00 / 2 ; and in the next bank
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld c, 0
    call Count
    ld sp, List
    jp Count
    ds 4, $D3
Count::
    inc c
    ret
    ds 4, $D3
Done::
    ld a, c
    cp LOW(BELOW + ABOVE + 2)
Checked::
    jr nz, Never
Wait:
    jr Wait
Never::
    jr Wait
SECTION "list", ROM0[$200]
List:
    REPT BELOW
    dw Count
    ENDR
SECTION "more", ROMX[$4000]
    REPT ABOVE
    dw Count
    ENDR
    dw Done
