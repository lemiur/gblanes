; Each time an instruction reads the hardware it can get something else, also when the
; loop or the call around it is followed to its end.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, $C000
    ld b, 2
.fill
    ldh a, [$FF04]
    ld [hl+], a
    ld c, 80
.delay
    dec c
    jr nz, .delay
    dec b
    jr nz, .fill
    ld a, [$C000]
    ld c, a
    ld a, [$C001]
    cp c
    jr z, SameTurn
OtherTurn::
    nop
SameTurn::
    ; One reading is equal to itself.
    ld a, [$C001]
    ld c, a
    ld a, [$C001]
    cp c
    jr nz, NeverOther
    ; The same routine twice.
    call Read
    ld d, a
    call Read
    cp d
    jr z, SameCall
OtherCall::
    nop
SameCall::
    ; A routine that a loop calls.
    ld hl, $C010
    ld b, 2
.calls
    call Read
    ld [hl+], a
    dec b
    jr nz, .calls
    ld a, [$C010]
    ld c, a
    ld a, [$C011]
    cp c
    jr z, SameInLoop
OtherInLoop::
    nop
SameInLoop::
    jr SameInLoop
NeverOther::
    jr NeverOther

Read::
    ldh a, [$FF04]
    ld c, 80
.delay
    dec c
    jr nz, .delay
    ret
