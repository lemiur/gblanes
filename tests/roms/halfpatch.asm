; An interrupt handler in RAM that always gets a whole address, and code reached only
; through a guess that stores half of one. That must not cast doubt on the handler.
INCLUDE "head.inc"
SECTION "stat", ROM0[$48]
    jp $C800
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $C3
    ld [$C800], a
    ld a, LOW(Hook)
    ld [$C801], a
    ld a, HIGH(Hook)
    ld [$C802], a
    ld a, 2
    ldh [$FFFF], a
    ei
; One of the three addresses is no code, so the other two are only a guess.
    ldh a, [$FF04]
    ld hl, One
    and a
    jr z, .go
    ld hl, Half
    dec a
    jr z, .go
    ld hl, $3000
.go
    call JumpHL
.stop::
    jr .stop
JumpHL::
    jp hl
One::
    ld b, 1
    ret
Half::
    ld a, $30
    ld [$C802], a
    ret
Hook::
    push af
    ld a, 1
    ld [$C901], a
    pop af
    reti
SECTION "none", ROM0[$3000]
    ds $200, $FF
