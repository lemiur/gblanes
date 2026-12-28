; A routine pushes its own address twice. So each of its first two `ret`s leads to its start
; again, and only the third one to the caller. What the `ret` finds depends on where it led
; before.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Rounds
Behind::
    jr Again
Rounds:
    xor a
    ldh [$FF80], a
    ld hl, Step
    push hl
    push hl
Step::
    ldh a, [$FF80]
    inc a
    ldh [$FF80], a
Last::
    ret
