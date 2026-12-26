; One `ret` runs three routines, one after the other: their addresses are on the stack. The
; middle one is a routine that others call, too, and the first one is from a table.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    call Middle
    call Last
    call Chain
AfterChain::
    ld a, d
    cp 3
Checked::
    jr nz, Never
Wait:
    jr Wait
Never::
    jr Wait
Chain:
    ld d, 0
    ld hl, Last
    push hl
    ld hl, Middle
    push hl
    ldh a, [$FF04]
    and 1
    add a, a
    ld c, a
    ld b, 0
    ld hl, Firsts
    add hl, bc
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    push hl
    ret
Firsts:
    dw One, Two
    ds 4, $D3
One::
    ld d, 1
    ld e, 5
    ret
    ds 4, $D3
Two::
    ld d, 1
    ld e, 6
    ret
    ds 4, $D3
Middle::
    inc d
    ld e, 7
    ret
    ds 4, $D3
Last::
    inc d
    ret
