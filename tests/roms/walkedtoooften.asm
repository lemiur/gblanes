; A routine jumps to the address in two cells. Each of the many places it leads to stores the next one
; there, so there is one more with each pass, until the routine was walked too often. Some of the last
; ones can also store the address of data. That this is none is only seen when it was walked. The routine
; is not walked again then, so it still leads there, but nothing says any more that this is right.
INCLUDE "head.inc"
MACRO next ; go to \1 the next time
    ld a, LOW(\1)
    ld [$C000], a
    ld a, HIGH(\1)
    ld [$C001], a
ENDM
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    next State0
Again:
    call Goes
    jr Again
Goes::
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
    jp hl
SECTION "states", ROM0[$200]
FOR N, 230
DEF M = N + 1
State{d:N}:
IF N >= 185 && N < 205
    ldh a, [$FF05]
    or a
    jr z, .right
    next Data{d:N}
    ret
.right:
ENDC
IF N < 229
    next State{d:M}
ENDC
    ret
ENDR
FOR N, 185, 205
Data{d:N}::
REPT 5
    db 4, 12, 20, 28
ENDR
    db $CD ; a call
    dw More{d:N}
More{d:N}:
    db 5, 13, 21, 29, $D3
ENDR
