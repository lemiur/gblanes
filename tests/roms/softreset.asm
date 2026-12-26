; An interrupt handler that can start the program over: it pushes the address of the start and
; returns there. What runs after that is no part of the handler, so the program does not have
; to expect that its own cells change at any time.
SECTION "vblank", ROM0[$40]
    jp VBlank
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    di
Reset:
    ld sp, $DFFF
    ld a, $01
    ldh [$FFFF], a
    ei
Main:
    ld a, $07
    ld [$C120], a
    nop
    ld a, $05
    ld [$C120], a
    nop
    ld a, [$C120]
    cp $05
    jr nz, Never
Fine::
    jr Main
Never::
    jr Never
VBlank:
    push af
    ldh a, [$FF00]
    and $0F
    jr z, Soft
    pop af
    reti
Soft::
    pop af
    ld hl, Reset
    push hl
    reti
