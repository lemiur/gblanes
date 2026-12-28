; A sound driver reads commands from a list. Each is looked up in a table and entered by way of
; `push bc; ret` in a helper that is called. Some take the return address from the stack first:
; then they end the whole routine. A list can call another one, so it is not known how much is
; on the stack at that `ret`. But what it takes from there was pushed just now. In `Done` that is
; the return address, which came from the stack before.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ld de, Song
    ld h, 1
    call Play
AfterPlay::
    ld a, h
    ld [$C000], a
    ld de, Short
    call Play
AfterShort::
    jr Again
Play:
    ld a, [de]
    inc de
    cp $80
    jr z, Inner
    cp $81
    jr z, Outer
    cp $82
    jr z, Done
    and 3
    add a, a
    ld c, a
    ld b, HIGH(Table)
    ld a, [bc]
    ld l, a
    inc c
    ld a, [bc]
    ld b, a
    ld c, l
    call Enter
AfterCommand::
    jr Play
Inner:
    push de
    ld de, Part
    jr Play
Outer:
    pop de
    jr Play
; This one takes its own return address and puts it back.
Done:
    pop hl
    ld a, h
    ld [$C001], a
    push hl
    ret
Enter:
    push bc
    ret
Note::
    inc hl
    ret
Rest::
    pop af
    ld a, 1
    ret
Silence::
    pop af
    ld h, 0
    ret
Song:
    db 0, $80, 0, 1, 0, 2
Part:
    db 0, 3, $81
Short:
    db 0, 3, $82
SECTION "table", ROM0[$1000]
Table:
    dw Note, Rest, Silence, Note
