; A call that is never taken leads into a buffer for texts. What is there changes all the time,
; and is no code.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "main", ROM0[$150]
Handler:
    push af
; There is no cartridge RAM, so this is $FF.
    ld a, [$A000]
    cp $12
    call z, $C000
After::
    pop af
    reti
; Copy 16 bytes from HL to the buffer.
Show:
    ld de, $C000
    ld b, 16
.copy
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, .copy
    ret
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
Again:
FOR n, 8
    ld hl, Texts + n * 16
    call Show
ENDR
    ei
    halt
    di
    jr Again
Texts:
    db "Once upon a time"
    db "there lived three"
    db "small bears in a"
    db " wooden house, qu"
    db "ite far from any"
    db "PLACE WITH ROADS"
    db "/ and = signs %&"
    db "0123456789+-*;<>"
