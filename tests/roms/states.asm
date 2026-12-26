; A state machine dispatched through a jump table that follows an rst. Each
; state is only reachable once the one before it has been walked.
SECTION "rst28", ROM0[$28]
    add a
    pop hl
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF90], a
.loop::
    call Dispatch
    jr .loop
Dispatch::
    ldh a, [$FF90]
    rst $28
    dw State0, State1, State2, Unused
State0::
    ld a, 1
    ldh [$FF90], a
    ret
State1::
    ld a, 2
    ldh [$FF90], a
    ret
State2::
    xor a
    ldh [$FF90], a
    ret
Unused::
    ld a, $77
    ld [$C000], a
    ret
