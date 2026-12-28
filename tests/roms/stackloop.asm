; Something that is never set counts the rounds, but the loop also ends where the stack says so.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFF0
    ld hl, Second
    push hl
    ld hl, Again
    push hl
    push hl
Again::
    ld a, [$C0F0]
    inc a
    ld [$C0F0], a
    cp 9
    jr nc, Done
    pop hl
    push hl
JumpByStack::
    ret
    db $D3
Second::
    inc c
Done:
    jr Done
