; A routine calls into another bank 12 times in a row, always through the same helper. The helper
; takes what the caller has saved from the stack. All of these calls come back through one piece of
; code. Only what its `ret` finds on the stack differs, and each call is only found when the one
; before it has come back. That does not take a pass of its own for each.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Script
    jr Again
; Calls HL in bank A.
Far:
    ld [$2000], a
    ld d, h
    ld e, l
    pop hl
    pop bc
    pop af
    push hl
    push af
    ld hl, Back
    push hl
    push de
    ret
Back:
    pop af
    ret
Script:
    REPT 12
    push af
    push bc
    ld hl, Work
    ld a, BANK(Work)
    call Far
    ENDR
Last::
    ld b, 1
    ret
SECTION "work", ROMX, BANK[2]
Work::
    ret
