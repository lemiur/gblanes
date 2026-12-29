; A routine puts the addresses of two others on the stack, in an order that is only known when the
; program runs, and its `ret` goes to the first of them. That one returns to the second, and that to
; the caller. The analysis does not find out where this `ret` goes. So it cannot say that a call of
; the routine never returns. That is only so for `Stay`.
INCLUDE "head.inc"

SECTION "main", ROM0[$150]

Start:
    ld sp, $DFF0
    call Order
    ldh a, [$FF04]
    rra
    jr c, Both
Never:
    call Stay
Both:
    call Run
Behind:
    jr Both

Stay:
    jr Stay

Order:
    ldh a, [$FF04]
    and 1
    ld [$C010], a
    xor 1
    ld [$C011], a
    ret

Run:
    ld de, $C010
    ld b, 2
.next:
    ld a, [de]
    inc e
    ld hl, Table
    call Entry
    push hl
    dec b
    jr nz, .next
    ld c, $20
Leave:
    ret

; HL = word A of the table at HL.
Entry:
    add a, a
    add a, l
    ld l, a
    jr nc, .same
    inc h
.same:
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ret

Table:
    dw First, Second

First:
    ld a, c
    ld [$C020], a
    ret

Second:
    ld a, c
    ld [$C021], a
    ret
