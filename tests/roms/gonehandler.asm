; A list of scenes as in `scenes`: until the end of the list is known, the search finds the address of
; a routine in the middle of a text. That routine would enable the interrupt of the timer. When it
; turns out that nothing leads there, the handler has to go as well. It would change a cell.
SECTION "vblank", ROM0[$40]
    reti
SECTION "timer", ROM0[$50]
    jp Timer
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wScene EQU $C000
Start:
    ld sp, $DFFF
    xor a
    ld [wScene], a
    ld [$C001], a
    inc a
    ldh [$FFFF], a
    ei
Again:
    call Play
    ldh a, [$FF04]
    ld [wScene], a
    ld a, [$C001]
    cp 7
    jr z, ByTimer
NotYet::
    jr Again
ByTimer::
    jr Again
Play:
    ld a, [wScene]
    add a, a
    ld e, a
    ld d, 0
    ld hl, Scenes
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
SkipText:
    ld a, [hl+]
    cp $FF
    jr nz, SkipText
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Scenes:
    dw Scene1, Scene2, Scene3, Scene2
Scene1:
    db $20
    dw Never
    db $10, $C2, $30, $C3, $50, $C4, $FF
    dw First
Scene2:
    db $20, $31, $22, $35, $24, $39, $26, $3D, $28, $33, $2A, $37, $2C, $3B, $2E, $3F
    db $21, $30, $25, $32, $29, $34, $2D, $36, $23, $38, $27, $3A, $2B, $3C, $2F, $FF
    dw Second
Scene3:
    db $20, $21, $22, $23, $24, $FF
    dw Third
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
Third::
    ld b, 3
    ret
Never:: ; without the byte $FF, which would be the end of a text
    ld a, 5
    ld c, $FE
    inc c
    ldh [c], a
    ret
Timer::
    push af
    ld a, 7
    ld [$C001], a
    pop af
    reti
