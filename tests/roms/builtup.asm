; Code in RAM that is put together in memory that was cleared before. The operand is filled in
; later, with an address that is not known, so it is not certain to be zero.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "main", ROM0[$150]
Handler:
    push af
    push de
    call $C000
AfterCode::
    ld a, e
    ld [$C100], a
    pop de
    pop af
    reti
Start:
    ld sp, $DFFF
    call Build
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
; It is $C001 in fact, but the timer has a part in it.
    ldh a, [$FF04]
    ld b, a
    ldh a, [$FF04]
    xor b
    add 1
    ld l, a
    ldh a, [$FF04]
    ld b, a
    ldh a, [$FF04]
    xor b
    add $C0
    ld h, a
Fill::
    ld [hl], $12
    halt
    jr Again
; Clear 16 bytes, then write `ld de, 0` and `ret`.
Build:
    ld hl, $C000
    ld b, 16
    xor a
.clear
    ld [hl+], a
    dec b
    jr nz, .clear
    ld hl, $C000
    ld a, $11
    ld [hl+], a
    inc hl
    inc hl
    ld [hl], $C9
    ret
