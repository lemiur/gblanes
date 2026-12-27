; A list of scenes: each is a text of any length, and behind it is the address of a routine.
; Nothing limits which scene is next. But the list is over where the first scene starts: what
; would be an entry behind that leads into memory that nothing is known about.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wScene EQU $C000
Start:
    ld sp, $DFFF
    xor a
    ld [wScene], a
Again:
    call Play
    ldh a, [$FF04]
    ld [wScene], a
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
; In the middle of the text it looks like the address of a routine.
Scene1:
    db $20
    dw Never
    db $10, $C2, $30, $C3, $50, $C4, $FF
    dw First
Scene2:
    db $20, $21, $22, $23, $24, $25, $26, $27, $28, $29, $2A, $2B, $2C, $2D, $2E, $2F
    db $20, $21, $22, $23, $24, $25, $26, $27, $28, $29, $2A, $2B, $2C, $2D, $2E, $2F, $FF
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
Never::
    ld b, 4
    ret
