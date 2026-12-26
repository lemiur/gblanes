; A store whose address nothing tells, and what is only known if it missed. At the end a
; jump that goes where nothing tells either.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ld [$C000], a
Before::
    ld a, [$C000]
    ldh a, [$FF04]
    ld l, a
    ldh a, [$FF05]
    ld h, a
Anywhere::
    ld [hl], 5
Relies::
    ld a, [$C000]
    call Read
    ld a, 2
    ld [$C000], a
Fresh::
    ld a, [$C000]
    ldh a, [$FF04]
    ld l, a
    ldh a, [$FF05]
    ld h, a
Blind::
    jp hl
Read:
InRoutine::
    ld a, [$C000]
    ret
SECTION "seen", ROM0[$300]
Seen::
    jr Seen
