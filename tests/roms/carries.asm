; A dispatcher with its table behind the call. The number is doubled and added to the address of
; the table, and there is a carry in each of the two steps. An interrupt can change the number at
; any time, but not between two uses of what was read: whether there is a carry follows from the
; same number as the slot does. If that gets lost, slots one and two pages on count as well. What
; is there looks like more of the table, but it is a list of numbers and one of pictures.
SECTION "dispatch", ROM0[$0]
    pop hl
    rst $08
    jp hl
SECTION "word", ROM0[$8]
    add a, a
    jr Carry
Read:
    rst $28
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ret
SECTION "carry", ROM0[$13]
Carry:
    jr nc, Read
    inc h
    jr Read
SECTION "add", ROM0[$28]
    add a, l
    ld l, a
    ret nc
    inc h
    ret
SECTION "vblank", ROM0[$40]
    jp Frame
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [$C000], a
    ld [$C001], a
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    call Step
    call Draw
    jr Again
Frame:
    push af
    ldh a, [$FF04]
    and 1
    ld [$C000], a
    pop af
    reti
; The same routine for the pictures.
Draw:
    ld hl, Pictures
    ld a, [$C001]
    rst $08
    ld a, [hl]
    ld [$C002], a
    ld a, [$C001]
    inc a
    and 1
    ld [$C001], a
    ret
SECTION "step", ROM0[$2D3]
Step:
    ld a, [$C000]
    rst $00
Table::
    dw First, Second
First::
    ld a, [$C000]
    xor 1
    ld [$C000], a
    ret
Second::
    ld a, [$C000]
    xor 1
    ld [$C000], a
    ret
; One page on are numbers that could be addresses of code as well.
SECTION "numbers", ROM0[$3D7]
    db $51, $01, $54, $01, $57, $01
SECTION "pictures", ROM0[$4D7]
Pictures::
    dw Red, Blue
Red::
    db $14, $E0, $99, $10, $11, $12, $13, $20, $21, $22, $23, $00
Blue::
    db $14, $E0, $99, $20, $21, $22, $23, $00, $01, $02, $03, $00
