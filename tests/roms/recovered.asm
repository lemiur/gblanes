; A table has two entries, but nothing in the code shows that the number for it is never higher.
; What follows looks like the address of a routine that changes the return address of its
; caller. Only later it turns out that it calls something that is no code. By then the loop has
; a symbol for the return address, and keeps it. But the routine returns as always, and that
; shows when it is walked inside its caller.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FF05], a
    call Work
Back::
    jr Back
Work::
    ld c, 3
.outer
    ld hl, $C200
    ld b, 4
.middle
    ld d, 5
.inner
    ld a, [hl]
    add b
    ld [hl+], a
    ldh a, [$FF05]
    and 3
    call Pick
    dec d
    jr nz, .inner
    ld a, l
    add 12
    ld l, a
    dec b
    jr nz, .middle
    dec c
    jr nz, .outer
    ret
Pick:
    push hl
    push de
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    pop de
    jp hl
Table:
    dw One, Two
    dw NoCode, NoCode
One:
    pop hl
    inc e
    ret
Two:
    pop hl
    dec e
    ret
NoCode:
    pop hl
    push hl
    ld hl, sp + 4
    ldh a, [$FF04]
    ld [hl+], a
    ldh a, [$FF04]
    ld [hl], a
    pop hl
    call c, Worse
    ret
Worse:
    inc a
    db $D3
