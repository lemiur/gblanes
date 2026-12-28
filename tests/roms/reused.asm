; The memory of a routine in RAM is used for a variable in between, with many different values,
; and the routine is copied there again before it is called.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "main", ROM0[$150]
Handler:
    push af
    ld a, [$C100]
    or a
    jr z, Done
    call $C000
AfterCode::
    ld [$C101], a
Done:
    pop af
    reti
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
Again:
; While this is 0, the handler does not call the routine.
    xor a
    ld [$C100], a
    ldh a, [$FF04]
    ld [$C000], a
    ld a, [$C000]
    ld [$C102], a
FOR n, 20
    ld a, $80 + n
    ld [$C000], a
ENDR
    ld hl, Stub
    ld de, $C000
    ld b, Stub.end - Stub
.copy
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, .copy
    ld a, 1
    ld [$C100], a
    ei
    halt
    di
    jp Again
Stub:
    inc a
    ret
.end
