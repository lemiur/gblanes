; Routines with a loop are executed outright if everything is known. These store through a
; pointer that they read from the timer on the way. Afterwards the other cells are not what they
; were: the pointer can have hit them.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start::
    ld sp, $CF00
    ld a, 5
    ld [$D000], a
    ld [$D001], a
    call Hit
    cp 5
    jr nz, WasHit
IsSame::
    nop
WasHit::
    ; Nothing is stored through a pointer here.
    ld a, 5
    ld [$D010], a
    call Miss
    cp 5
Untouched::
    jr nz, Never
    jr Start
Never::
    nop
    jr Start

Hit::
    ld c, 3
.round:
    dec c
    jr nz, .round
    ldh a, [$FF04]
    and 1
    ld l, a
    ld h, $D0
    ld [hl], 9
    ld a, [$D001]
    ret

Miss::
    ld c, 3
.round:
    dec c
    jr nz, .round
    ldh a, [$FF04]
    and 1
    ld b, a
    ld a, [$D010]
    ret
