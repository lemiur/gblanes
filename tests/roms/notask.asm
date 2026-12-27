; A table that seems to be longer at first than it is. What would be its next entry leads to data
; that looks like a task switch: it loads the stack pointer from memory and returns. When it is
; known that this is no code, no other task is left that could change a cell. So `wKind` can only
; be what was stored last, or what the store through the pointer left there.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wState EQU $C000
DEF wKind EQU $C010
Start:
    ld sp, $DFFF
    xor a
    ld [wState], a
Again:
    ld a, 2
    ld [wKind], a
    ldh [$FF80], a
    xor a
    ld [wKind], a
    ; This changes `wKind` or the cell behind it.
    ldh a, [$FF04]
    and 1
    add a, LOW(wKind)
    ld l, a
    ld h, HIGH(wKind)
    ld [hl], 1
    ld a, [wKind]
    add a, a
    ld e, a
    ld d, 0
    ld hl, Kinds
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Kinds:
    dw Zero, One, Two
Zero::
    ld b, 0
    jr Go
One::
    ld b, 1
    jr Go
Two::
    ld b, 2
    jr Go
; The next state is looked up in a table by the one before.
Go:
    ld a, [wState]
    ld e, a
    ld d, 0
    ld hl, Next
    add hl, de
    ld a, [hl]
    ld [wState], a
    add a, a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Table:
FOR N, 16
    dw State{d:N}
ENDR
; Never used as an address.
    dw NoCode
Next:
FOR N, 16
    db (N + 1) % 16
ENDR
FOR N, 16
State{d:N}::
    ld a, N
    ld [$C001], a
    jp Again
ENDR
NoCode::
    db $21, $20, $C0, $2A, $66, $6F, $F9, $C9
