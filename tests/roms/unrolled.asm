; Much memory is cleared without a loop, by a routine that gets the number from its caller. A
; jump in RAM is put there later. That it was cleared does not make it uncertain.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "main", ROM0[$150]
Handler:
    push af
    call $C000
AfterHook::
    pop af
    reti
; Store A in 32 bytes from HL on.
Fill:
REPT 32
    ld [hl+], a
ENDR
    ret
Start:
    ld sp, $DFFF
    xor a
    ld hl, $C000
    call Fill
    ld a, $C3
    ld [$C000], a
    ld a, LOW(Hook)
    ld [$C001], a
    ld a, HIGH(Hook)
    ld [$C002], a
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    halt
    jr Again
Hook:: ld a, 5
    ret
