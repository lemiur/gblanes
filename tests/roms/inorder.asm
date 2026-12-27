; Two addresses are stored to the same two cells, one right after the other. Interrupts are
; off, so nobody sees the first one, or the second one while only half of it is there. The
; handler jumps to the second one.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, LOW(Before)
    ld [$C000], a
    ld a, HIGH(Before)
    ld [$C001], a
    ld a, 1
    ldh [$FFFF], a
    ei
    nop
Again:
    di
    ld a, LOW(First)
    ld [$C000], a
    ld a, HIGH(First)
    ld [$C001], a
    ld a, LOW(Second)
    ld [$C000], a
    ld a, HIGH(Second)
    ld [$C001], a
    ei
    halt
    nop
    jr Again
Handler:
    push af
    push hl
    call Go
    pop hl
    pop af
    reti
Go:
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
Jump::
    jp hl
SECTION "a", ROM0[$210]
First::
    ret
SECTION "b", ROM0[$220]
Mixed::
    ret
SECTION "c", ROM0[$230]
Before::
    ret
SECTION "d", ROM0[$320]
Second::
    ret
