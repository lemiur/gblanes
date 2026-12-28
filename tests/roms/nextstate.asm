; The next state is looked up in a table by the one before. Nothing limits it, but no way leads to
; more than these. Trying every value of the byte also brings what is behind the tables, and that
; must not make the targets less certain that are known from what is stored.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [$C000], a
Again:
    ld a, [$C000]
    ld e, a
    ld d, 0
    ld hl, Next
    add hl, de
    ld a, [hl]
    ld [$C000], a
    add a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Next:
FOR N, 20
    db (N + 7) % 20
ENDR
Table:
FOR N, 20
    dw State{d:N}
ENDR
    dw $FFFF
FOR N, 20
State{d:N}::
    ld a, N
    ld [$C001], a
    jp Again
ENDR
