; A routine that stores its own address where the handler reads where to jump. At first a computed
; address leads there, and nothing speaks against that. Later more numbers are found that are
; stored there, and one of them is no code. Then only the routine itself stores its address whole,
; so it is still a guess.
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
    ldh a, [$FF04]
    and $20
    add LOW(First)
    ld [wTo], a
    ld a, HIGH(First)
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
    jp hl
Leave::
    pop hl
    pop af
    reti
SECTION "states", ROM0[$200]
First::
    ld a, 1
    ld [wNumber], a
    ldh a, [$FF04]
    and $60
    ld [wTo], a
    ld a, HIGH(First)
    ld [wTo + 1], a
    jp Leave
SECTION "other", ROM0[$240]
Other::
    ld a, 2
    ld [wNumber], a
    jp Leave
SECTION "data", ROM0[$260]
    db $D3, $DD, $FC
SECTION "own", ROM0[$220]
Own::
    ld a, LOW(Own)
    ld [wTo], a
    ld a, HIGH(Own)
    ld [wTo + 1], a
    jp Leave
SECTION "ram", WRAM0
wTo: ds 2
wNumber: ds 1
