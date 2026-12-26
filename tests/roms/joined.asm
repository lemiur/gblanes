; Two routines go on with the same code. It calls `rst $00`, which leaves its own frame before
; it jumps. Where that call has put its return address counts for each routine by itself.
SECTION "rst0", ROM0[$0]
    pop hl
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call From0
    call From2
    jr Again
From0:
    ldh a, [$FF04]
    and 1
    jr Common
From2:
    ldh a, [$FF04]
    and 1
    add a, 2
Common:
    push bc
    rst $00
    dw Inner0, Done, Inner2, Done
Inner0:
    ldh a, [$FF04]
    and 1
    rst $00
    dw First, Second
Inner2:
    ldh a, [$FF04]
    and 1
    rst $00
    dw Third, Fourth
First::
    ld c, 1
    jr Done
Second::
    ld c, 2
    jr Done
Third::
    ld c, 3
    jr Done
Fourth::
    ld c, 4
Done:
    pop bc
    ret
