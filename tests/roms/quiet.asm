; What an interrupt handler may have changed before interrupts were switched off is as
; unknown afterwards as it was before. From then on it stays the same.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 3
    ldh [$FF90], a
    ; nothing is enabled yet
    ei
    nop
    ldh a, [$FF90]
    cp 3
NotYet::
    jr nz, Never
    ld a, 1
    ldh [$FFFF], a
    call Wait
    di
    ldh a, [$FF90]
    ld b, a
    cp 3
    jr z, StillThree
Changed::
    nop
StillThree::
    ldh a, [$FF90]
    cp b
Twice::
    jr nz, Never
    ld a, 4
    ldh [$FF90], a
    ldh a, [$FF90]
    cp 4
Stored::
    jr nz, Never
    ; the same, but the routine that is called switches them off
    ei
    ld a, 5
    ldh [$FF90], a
    call Wait
    call Get
    cp 5
    jr z, StillFive
ByCall::
    nop
StillFive::
    ; and by disabling the only one
    ei
    ld a, 6
    ldh [$FF90], a
    call Wait
    xor a
    ldh [$FFFF], a
    ldh a, [$FF90]
    cp 6
    jr z, StillSix
ByMask::
    nop
StillSix::
    ld a, 7
    ldh [$FF90], a
    ldh a, [$FF90]
    cp 7
Masked::
    jr nz, Never
.stop
    jr .stop
Never::
    jr Never
Get:
    di
    ldh a, [$FF90]
    ret
Wait:
    ld de, $2000
.wait
    dec de
    ld a, d
    or e
    jr nz, .wait
    ret
Handler:
    push af
    ld a, 9
    ldh [$FF90], a
    pop af
    reti
