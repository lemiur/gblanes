; Code that belongs to two routines uses other addresses in each of them. In one it is
; known what is there, so nothing has to ask for the address. It is listed all the same.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ldh a, [$FF04]
    and 7
    ld c, a
    ld b, 0
    call Indexed
    ld bc, $0040
    call Common
.stop
    jr .stop
Indexed::
    nop
Common::
    ld hl, $C100
    add hl, bc
    swap [hl]
SharedRead::
    or [hl]
    ld [hl], a
    ldh a, [$FF44]
    and 1
    ret z
    inc a
    ret
