; A routine without a loop clears memory with the number that its caller hands over. A jump in
; RAM is put there later. That it was cleared does not make it uncertain.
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
; Store A in four bytes from HL on.
Fill:
    ld [hl+], a
    ld [hl+], a
    ld [hl+], a
    ld [hl+], a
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
