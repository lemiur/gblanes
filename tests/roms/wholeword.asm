; Where the handler jumps is stored whole in two places. Later the same two cells hold a number
; that is no address, and a flag keeps the handler from using it. That number can be nearly
; anything, but it says nothing against the two addresses.
SECTION "timer", ROM0[$50]
    jp Timer
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [wNumber], a
    ld a, LOW(First)
    ld [wTo], a
    ld a, HIGH(First)
    ld [wTo + 1], a
    ld a, 4
    ldh [$FFFF], a
    ei
    halt
    nop
    ld a, LOW(Second)
    ld [wTo], a
    ld a, HIGH(Second)
    ld [wTo + 1], a
    halt
    nop
    ld a, 1
    ld [wNumber], a
    ldh a, [$FF04]
    ld [wTo], a
    ldh a, [$FF44]
    and 7
    ld [wTo + 1], a
.stop
    halt
    nop
    jr .stop
Timer::
    push af
    push hl
    ld a, [wNumber]
    and a
    jr nz, Leave
    ld hl, wTo
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Go::
    jp hl
First::
    ld a, 1
    ld [wSeen], a
    jr Leave
Second::
    ld a, 2
    ld [wSeen], a
Leave::
    pop hl
    pop af
    reti
SECTION "ram", WRAM0
wTo: ds 2
wNumber: ds 1
wSeen: ds 1
