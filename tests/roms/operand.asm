; The byte before `TaskTwo` is the distance of a `jr`, and it has the value of an `rst`. That
; does not make `TaskTwo` a place where a call returns to: its address was put on the stack
; by hand.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CEFF
    ld hl, TaskTwo
    push hl
    ld [OtherStack], sp
    ld sp, $CFFF
TaskOne:
    ld b, 1
    call Yield
    ld a, b
    cp c
    jr TaskOne
ASSERT LOW(TaskOne - TaskTwo) & $C7 == $C7
TaskTwo:
    ld b, 2
    call Yield
    ld a, b
    cp 2
    jr z, TaskTwo
    jr TaskTwo
Yield:
    ld hl, OtherStack
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld [OtherStack], sp
    ld sp, hl
    ld e, 3
    ret
SECTION "stacks", WRAM0[$C100]
OtherStack:
    ds 2
