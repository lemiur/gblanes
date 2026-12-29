; What is enabled is copied to `IE` behind a table: the loop only counts the lower half of the
; address, and which of two tables it is depends on the hardware. So it takes a while until it is
; known that this store can be in `IE` at all, and which handlers there are. Then what was found
; before is not true any more: one of them changes a cell.
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "lcd", ROM0[$48]
NoLcd::
    db $3E, $01, $C9
SECTION "timer", ROM0[$50]
    jp Timer
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [$C000], a
    inc a
    ldh [$FFFF], a
    ld hl, First
    ldh a, [$FF04]
    and 1
    jr z, Chosen
    ld hl, Second
Chosen:
    ld c, $FC
    ld b, 4
Copy:
    ld a, [hl+]
    ldh [c], a
    inc c
    dec b
    jr nz, Copy
    ei
Again:
    ld a, [$C000]
    cp 7
    jr z, ByTimer
NotYet::
    jr Again
ByTimer::
    jr Again
Handler:
    reti
Timer::
    push af
    ld a, 7
    ld [$C000], a
    pop af
    reti
First:
    db 1, 2, 3, $05
Second:
    db 5, 6, 7, $04
