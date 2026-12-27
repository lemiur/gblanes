; The routine that is called only comes back through a table without a limit. What it leads to
; starts in the middle of the first instruction after the call. But that instruction is only
; reached because of it, so it says nothing against it.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Caller
    jr Again
Caller:
    call Choose
After::
    ld bc, $0C04
    ret
Choose:
    ldh a, [$FF04]
    add a, a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Table:
    dw After + 1, After + 1
    dw $E3E3, $E3E3
