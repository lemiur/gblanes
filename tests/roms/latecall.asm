; The byte before `TaskTwo` is the distance of a `jr`, and it has the value of an `rst`. That does
; not make it a place where a call returns to, but this `jr` is only found when everything else is
; known: its address is stored through a pointer. So the task switch has to be looked at again.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CEFF
    ld hl, TaskTwo
    push hl
    ld [OtherStack], sp
    ld sp, $CFFF
    ld hl, Next
    ld a, LOW(TaskOne)
    ld [hl+], a
    ld a, HIGH(TaskOne)
    ld [hl+], a
    ld a, LOW(TaskOne)
    ld [hl+], a
    ld [hl], HIGH(TaskOne)
TaskOne:
    call Yield
    ldh a, [$FF04]
    and 2
    ld l, a
    ld h, HIGH(Next)
    ld a, LOW(Last)
    ld [hl+], a
    ld [hl], HIGH(Last)
    ld a, [Next]
    ld l, a
    ld a, [Next + 1]
    ld h, a
    jp hl
    ds 15
Last::
    jr TaskOne
ASSERT LOW(TaskOne - TaskTwo) & $C7 == $C7
TaskTwo::
    call Yield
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
    dw
SECTION "next", WRAM0[$C200]
Next:
    dw
    dw
