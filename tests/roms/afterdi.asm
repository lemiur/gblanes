; An interrupt handler can change a cell until interrupts are turned off. A routine that is
; called after that finds what the handler has left. The cell is the low half of an address.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
Again:
    ld a, LOW(Mine)
    ld [$C000], a
    ei
    nop
    di
    call Go
    ; Here no interrupt can have come since the cell was stored.
    ld a, LOW(Fresh)
    ld [$C002], a
    call GoFresh
    jr Again
Go:
    ld a, [$C000]
    ld l, a
    ld h, HIGH(Mine)
Jump::
    jp hl
GoFresh:
    ld a, [$C002]
    ld l, a
    ld h, HIGH(Fresh)
JumpFresh::
    jp hl
Handler:
    push af
    ld a, LOW(ByHandler)
    ld [$C000], a
    ld a, LOW(TooLate)
    ld [$C002], a
    pop af
    reti
SECTION "a", ROM0[$210]
Mine::
    ret
SECTION "b", ROM0[$220]
ByHandler::
    ret
SECTION "c", ROM0[$310]
Fresh::
    ret
SECTION "d", ROM0[$320]
TooLate::
    ret
