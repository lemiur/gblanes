; Two paths share a `ret`. One pushes an address to return to; the other has saved a register
; and never takes it back. The program never goes there, but the listing cannot know that.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF80], a
Again:
    ld hl, $1234
    call Shares
    jr Again
Other:
    ldh a, [$FF44]
    jr Again
Shares:
    ldh a, [$FF80]
    or a
    jr nz, Saves
    ld de, Behind
    push de
    jr Leave
Saves:
    push hl
Leave:
    ret
Behind::
    ret
