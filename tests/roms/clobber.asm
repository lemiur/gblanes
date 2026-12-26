; A handler that does not restore all registers only works if it arrives while the program
; waits for it. Then those registers are different afterwards.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF90], a
    ld a, 1
    ldh [$FFFF], a
    ld b, 1
    ld c, 2
    ei
    halt
    nop
    ld a, b
    cp 1
    jr z, StillOne
ByHalt::
    nop
StillOne::
    ld a, c
    cp 2
Kept::
    jr nz, Never
    xor a
    ldh [$FF90], a
    ld b, 1
.wait
    ldh a, [$FF90]
    and a
    jr z, .wait
    ld a, b
    cp 1
    jr z, StillOneAgain
ByLoop::
    nop
StillOneAgain::
    jr StillOneAgain
Never::
    jr Never
Handler:
    push af
    ld a, 1
    ldh [$FF90], a
    inc b
    pop af
    reti
