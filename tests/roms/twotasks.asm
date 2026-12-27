; Two tasks with a stack each take turns. `Yield` notes the stack pointer of one and returns on
; the stack of the other. The registers it does not restore are then those of the other task.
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
    cp 1
    jr z, TaskOne
OtherRegister::
    ; Both leave `Yield` with this.
    ld a, e
    cp 3
AlwaysSame::
    jr nz, TaskOne
    jp TaskOne
TaskTwo:
    ld b, 2
    call Yield
    ld a, b
    cp 2
    jr z, TaskTwo
OtherWay::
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
