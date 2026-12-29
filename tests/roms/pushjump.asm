; A helper that jumps to BC with `push bc` and `ret`. The first caller only takes routines that leave 1
; in E, and the second one a routine that leaves 2. As the helper goes where its caller says, each of
; them only gets its own.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 1
    ld bc, One
    jr z, .go
    ld bc, Other
.go:
    call Helper
First::
    ld a, e
    ldh [$FF80], a
    ld bc, Two
    call Helper
Second::
    ld a, e
    ldh [$FF81], a
    jr Again
Helper::
    push bc
    ret
One:
    ld e, 1
    ret
Other:
    ld e, 1
    inc d
    ret
Two:
    ld e, 2
    ret
