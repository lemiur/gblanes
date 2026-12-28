; A far call that replaces its own return address. `Far` calls the code right behind it, and that
; puts the address of a routine, which its caller left in two cells, in the place where it would
; return to. So the `ret` there is a jump to that routine, which then returns behind `call Far`.
DEF wTarget EQU $C0D4
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, LOW(First)
    ld [wTarget], a
    ld a, HIGH(First)
    ld [wTarget + 1], a
    call CallFar
    ld a, LOW(Second)
    ld [wTarget], a
    ld a, HIGH(Second)
    ld [wTarget + 1], a
    call CallFar
Done::
    jr Done
CallFar:
    push bc
    call Far
Behind::
    pop bc
    ret
Far:
    call .behind
.behind
    push bc
    push af
    ld hl, wTarget + 1
    ld b, [hl]
    dec l
    ld c, [hl]
    ld hl, sp + 4
    ld [hl], c
    inc hl
    ld [hl], b
    pop af
    pop bc
Goes::
    ret
SECTION "first", ROM0[$1000]
First::
    ld a, 1
    ld [$C000], a
    ret
SECTION "second", ROM0[$1100]
Second::
    ld a, 2
    ld [$C001], a
    ret
