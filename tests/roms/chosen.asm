; The address of `Back` is pushed first. Then a comparison jumps to code that returns there. So
; does the `ret` behind the comparison, which is walked before anything else has led to `Back`.
; `Late` is the other way round: the first `ret` is found at once, the one after it is not. What
; it goes to is a routine of its own there, and leaves `B` as it was.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 1
    ld b, 0
    call Choose
    ldh a, [$FF04]
    and 1
    call Late
    ld a, b
    and a
    jr z, Again
Later::
    jr Again
Choose:
    ld hl, Back
    push hl
    cp 1
    jp z, One
    ret
One:
    ld b, 1
    ret
Back:
    ld a, b
    and a
    jr z, None
Some::
    ld a, 5
    ret
None:
    ld a, 6
    ret
Late:
    ld hl, After
    push hl
    ld b, 1
    cp 1
    ret z
    ld b, 0
    ret
    db 0, 0, 0
After:
    ld [$C000], a
    ret
