; The same last instructions are used in three ways. Two routines put an address on the stack
; first, so the `ret` leads there. Others call them, and there it is a return like any other. The
; listing says in how many of the copies it leads elsewhere.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call One
    call Two
    call Tail
    jr Again
One:
    ld hl, BackOne
    push hl
    jp Tail
Two:
    ld hl, BackTwo
    push hl
    jp Tail
Tail:
    pop hl
    push hl
    inc b
Leaves::
    ret
BackOne::
    inc c
    ret
BackTwo::
    inc d
    ret
