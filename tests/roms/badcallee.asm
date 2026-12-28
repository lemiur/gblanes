; A routine jumps through a table that is followed by other bytes, and nobody can see how large the
; index gets. Those bytes lead to data, and what is there cannot be code. It looks as if it took
; its return address from the stack, so it is walked inside the routine that jumps there. That is
; no reason to doubt that routine: only the entry of the table is wrong.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ; The timer is off and keeps what is stored, but nobody can see that here.
    ld a, 2
    ldh [$FF05], a
Again:
    call Choose
    jr Again
Choose:
    ldh a, [$FF04]
    and 1
    ld hl, Routines
    jr z, Even
    inc hl
    inc hl
Even:
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Routines:
    dw Plain
    dw ByTable
Plain::
    ld b, 1
    ret
ByTable::
    ldh a, [$FF05]
    call Follow
    dw First, Second, Third
    db LOW(Data), HIGH(Data)
Follow:
    pop hl
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
First::
    ld c, 1
    ret
Second::
    ld c, 2
    ret
Third::
    ld c, 3
    ret
Data::
    db $E1, $CD, LOW(Plain), HIGH(Plain), $B7, $28, $03, $C3, LOW(More), HIGH(More), $E9
More:
    ds $100, $D3
