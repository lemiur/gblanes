; A short piece of code is copied over the first bytes of a longer one, so that what runs is the
; short one and then the rest of the long one. What counts is which copy stored each byte last.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "main", ROM0[$150]
; Copy B bytes from HL to DE.
Copy:
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, Copy
    ret
MACRO put
    ld hl, \1
    ld b, \1.end - \1
    ld de, \2
    call Copy
ENDM
; Nothing on the way here says which of the two was copied last.
Handler:
    push af
    push bc
    push de
    push hl
    call $C040
    pop hl
    pop de
    pop bc
    pop af
    reti
Start:
    ld sp, $DFFF
    put Long, $C040
    ld a, 1
    ldh [$FFFF], a
Again:
; Both, one after the other.
    put Long, $C000
    put Short, $C000
    ld b, 0
    call $C000
AfterBoth::
    ld a, b
    ld [$C100], a
; The second one only sometimes.
    put Long, $C020
    ldh a, [$FF04]
    and 1
    jr z, .run
    put Short, $C020
.run
    call $C020
AfterOne::
; For the handler, which only runs in between.
    put Long, $C040
    ei
    halt
    di
    put Short, $C040
    ei
    halt
    di
    jr Again
; With the first three bytes replaced, the rest is `ld b, 4` and the jump.
Long:
    ld a, 5
    ld c, 6
    inc b
    jp After
.end
Short:
    ld hl, $1234
.end
After:: ld d, 1
    ret
