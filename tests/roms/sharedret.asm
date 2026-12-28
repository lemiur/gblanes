; Three pieces of code are entered with an address to return to and the number of a bank on the
; stack. All end with the same instructions, so what their `ret` finds depends on where control
; came from. None of it is a register that was saved. For the third there is also more on the
; stack.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ld d, 3
    ld e, 7
Turn:
    ld a, d
    cp 2
    jr z, Second
NotSecond::
    ld a, e
    cp 7
Unchanged::
    jr nz, Never
    ld c, 1
    ldh a, [$FF04]
    rra
    jr c, Other
    rra
    jr c, Deeper
    ld hl, BackOne
    push hl
    push bc
    ld hl, WorkOne
    jp hl
BackOne::
    dec d
    jr nz, Turn
    jp Again
Other:
    ld hl, BackTwo
    push hl
    push bc
    ld hl, WorkTwo
    jp hl
BackTwo::
    dec d
    jr nz, Turn
    jr Again
Deeper:
    push bc
    ld hl, BackThree
    push hl
    push bc
    ld hl, WorkThree
    jp hl
BackThree::
    pop bc
    dec d
    jr nz, Turn
    jp Again
Second::
    dec d
    jr Turn
Never::
    jr Never
WorkOne:
    ld a, 1
    ldh [$FF80], a
    jr Leave
WorkThree:
    ld a, 3
    ldh [$FF80], a
    jr Leave
WorkTwo:
    ld a, 2
    ldh [$FF80], a
Leave:
    pop bc
    ld a, c
    ld [$2000], a
    ret
