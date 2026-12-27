; An interrupt handler stores one of two addresses, depending on a check. The main program
; jumps there. A third one is only there as long as no interrupt has come.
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
Again:
    ei
    nop
    di
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
    call Jump
    jr Again
Jump::
    jp hl
Handler:
    push af
    ldh a, [$FF04]
    and 1
    jr z, .other
    ld a, LOW(One)
    ld [$C000], a
    ld a, HIGH(One)
    ld [$C001], a
    pop af
    reti
.other
    ld a, LOW(Other)
    ld [$C000], a
    ld a, HIGH(Other)
    ld [$C001], a
    pop af
    reti
SECTION "a", ROM0[$210]
Before::
    ret
SECTION "b", ROM0[$220]
Mixed::
    ret
SECTION "c", ROM0[$320]
One::
    ret
SECTION "d", ROM0[$430]
Other::
    ret
