; The sprites are copied from a page of which nothing is known. That can be any page of work RAM, but
; the hardware cannot copy from high RAM. So of two cells that nothing else reads, only the one in
; work RAM can have an effect.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
Again:
    call Stores
    ldh a, [$FF04]
    ldh [$FF46], a
    jr Again
Stores::
    ldh a, [$FF05]
    ldh [$FF90], a
    ld [$C080], a
    ret
