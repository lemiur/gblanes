; The handler enables interrupts again before it ends, so it can interrupt itself, and nothing but time
; limits how far down the stack goes. It is taken for granted that it does not grow into the cells
; that the program uses.
SECTION "timer", ROM0[$50]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $D000
    ld a, 4
    ldh [$FFFF], a
    ei
Again:
    call Saved
    push bc
    ld bc, 0
    call Cells
    pop bc
    ld bc, 0
    jr Again
Saved:: ; B is only saved and restored
    ldh a, [$FF06]
    ld b, a
    ret
Cells:: ; the first cell is read, the second one is not
    ld a, [$C100]
    ldh [$FF42], a
    ldh a, [$FF06]
    ld [$C100], a
    ld [$C101], a
    ret
Handler:
    push af
    push bc
    ei
    ldh a, [$FF05]
    ld b, a
    ldh [$FF43], a
    pop bc
    pop af
    reti
