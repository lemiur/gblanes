; A routine saves BC and leaves it on the stack on a way that is never taken. Nobody can see that
; here. The number in BC is small. Read as an address, it is in the empty space before the header,
; and what is there leads to the start of the program. That is no reset. Another routine does the
; same with a number that is an address in the logo, where the bytes in front look like a call.
; And a third one has the address of the instruction that sets the stack pointer. The program has
; been there, but nothing ever jumps to it.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    nop
Middle:
    ld sp, $DFFF
    ; The timer is off and keeps what is stored, but nobody can see that here.
    ld a, 1
    ldh [$FF05], a
Again:
    call Saves
    call SavesToo
    call SavesThird
    jr Again
Saves:
    ld bc, $00F8
    push bc
    ldh a, [$FF05]
    and a
    jr z, Leaves
    pop bc
    inc c
Leaves::
    ret
SavesToo:
    ld bc, $012E
    push bc
    ldh a, [$FF05]
    and a
    jr z, LeavesToo
    pop bc
    inc c
LeavesToo::
    ret
SavesThird:
    ld bc, Middle
    push bc
    ldh a, [$FF05]
    and a
    jr z, LeavesThird
    pop bc
    inc c
LeavesThird::
    ret
