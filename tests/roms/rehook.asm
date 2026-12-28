; A handler in RAM that is a return at first, then jumps to one routine after the other. One
; is only there for a while, and then the one before is put back.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    jp $C000
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $D9
    ld [$C000], a
    ld a, 1
    ldh [$FFFF], a
    ei
    halt
    di
    ld a, LOW(First)
    ld [$C001], a
    ld a, HIGH(First)
    ld [$C002], a
    ld a, $C3
    ld [$C000], a
    ei
    halt
    di
    ld a, LOW(Second)
    ld [$C001], a
    ld a, HIGH(Second)
    ld [$C002], a
    ei
    halt
    di
    ld a, [$C000]
    ld [$C010], a
    ld a, [$C001]
    ld [$C011], a
    ld a, [$C002]
    ld [$C012], a
    ld a, LOW(Third)
    ld [$C001], a
    ld a, HIGH(Third)
    ld [$C002], a
    ei
    halt
    di
    ld a, [$C010]
    ld [$C000], a
    ld a, [$C011]
    ld [$C001], a
    ld a, [$C012]
    ld [$C002], a
    ei
.stop
    halt
    jr .stop
; Each is on a page of its own. Halves of different addresses do not belong together.
SECTION "first", ROM0[$210]
First:: push af
    pop af
    reti
SECTION "mixed", ROM0[$320]
Mixed:: reti
SECTION "second", ROM0[$420]
Second:: push bc
    pop bc
    reti
SECTION "third", ROM0[$330]
Third:: push de
    pop de
    reti
