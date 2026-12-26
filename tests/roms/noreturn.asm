; Two routines that do not come back: one waits forever, the other goes where nothing in
; the program tells.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ldh a, [$FF04]
    and a
    jr z, CallAnywhere
CallForever::
    call Forever
    nop
CallAnywhere::
    call Middle
    nop
Forever:
    jr Forever
Middle:
    call Anywhere
    ret
Anywhere:
    ldh a, [$FF04]
    ld l, a
    ldh a, [$FF05]
    ld h, a
AnywhereJump::
    jp hl
