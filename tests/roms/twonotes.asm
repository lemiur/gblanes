; Two things are missing in the list of one jump, and it has to say both. `Jump` uses a table
; without a limit, and the word behind it points into the middle of an instruction in a routine
; that is better known. And which table it is comes from two cells. An interrupt handler changes
; them, too, so their halves can belong to different tables.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    ld a, LOW(Inner)
    ld [$C002], a
    ld a, HIGH(Inner)
    ld [$C003], a
    ldh a, [$FF04]
    ld hl, Outer
    call Dispatch
    jr Again
Dispatch:
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Known::
    ld bc, $0C04
    ld [$C000], a
    ret
Deeper::
    ld a, [$C002]
    ld l, a
    ld a, [$C003]
    ld h, a
    ldh a, [$FF04]
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Jump::
    jp hl
Fine::
    ld b, 2
    ret
Handler:
    push af
    ld a, LOW(Other)
    ld [$C002], a
    ld a, HIGH(Other)
    ld [$C003], a
    pop af
    reti
Outer:
    dw Known, Deeper
    dw $E3E3, $E3E3
SECTION "a", ROM0[$210]
Inner:
    dw Fine, Fine, Known + 1
    dw $E3E3, $E3E3
SECTION "b", ROM0[$320]
Other:
    dw Fine
    dw $E3E3, $E3E3
