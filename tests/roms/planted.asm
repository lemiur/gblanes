; An interrupt handler goes on with the task whose number is in `wNext`. At first four numbers
; are known. They lead to three tasks, and to an address that is no code. The first task then
; stores so many other numbers that no search follows them, and a stack pointer that comes from
; the other player. What is left are the addresses that the program puts on new stacks, which is
; only a guess, and the third task is found no more at all.
SECTION "vblank", ROM0[$40]
    jp Switch
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wNext EQU $C000
MACRO store
    ld a, LOW(\2)
    ld [\1], a
    ld a, HIGH(\2)
    ld [\1 + 1], a
ENDM
Start:
    ld sp, $DFFF
    ; the stack pointer of each task, and where it goes on
    store $C020, $C11E
    store $C11E, One
    store $C022, $C13E
    store $C13E, Two
    store $C024, $C15E
    store $C15E, Three
    store $C026, $C17E
    store $C17E, $FFFF
    ; one of two tasks starts anew
    ldh a, [$FF04]
    and 1
    ld c, a
    ld b, 0
    ld hl, Entries
    add hl, bc
    add hl, bc
    ld a, [hl+]
    ld d, [hl]
    ld e, a
    ld a, c
    swap a
    add a, a
    add $1E
    ld l, a
    ld h, $C1
    ld [hl], e
    inc hl
    ld [hl], d
    ld a, $20
    ld [wNext], a
    ld a, 1
    ldh [$FFFF], a
    ei
    halt
    ld a, $22
    ld [wNext], a
    halt
    ld a, $24
    ld [wNext], a
    halt
    ld a, $26
    ld [wNext], a
Done:
    halt
    jr Done
Switch:
    ld a, [wNext]
    ld l, a
    ld h, $C0
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld sp, hl
Jump::
    reti
Entries:
    dw One, Two
One::
    ldh a, [$FF01]
    ld [$C080], a
    ldh a, [$FF01]
    ld [$C081], a
FOR N, 65
    ld a, $80 + N
    ld [wNext], a
ENDR
.wait:
    halt
    jr .wait
Two::
    halt
    jr Two
Three::
    halt
    jr Three
