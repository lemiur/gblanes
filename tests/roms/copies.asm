; One jump that several routines share. Each of them limits the index in its own
; way, so each copy of the jump has its own targets.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ldh a, [$FF04]
    call FirstTwo
    ldh a, [$FF04]
    call LastTwo
.stop
    jr .stop
FirstTwo::
    and 1
    jp Shared
LastTwo::
    and 1
    add 2
    jp Shared
Shared::
    ld l, a
    ld h, 0
    add hl, hl
    ld de, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
.go::
    jp hl
Table: dw C1, C2, C3, C4, Unused
C1:: ld b, 1
    ret
C2:: ld b, 2
    ret
C3:: ld b, 3
    ret
C4:: ld b, 4
    ret
Unused:: ld b, 5
    ret
