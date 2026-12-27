; Two cells hold the address of the next entry of a table or two numbers, which together look like
; an address in the copy of work RAM. What lies there is no table, and nothing jumps to it.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
    ; two numbers where the pointer would lead
    ld a, LOW(NoCode)
    ld [$DA47], a
    ld a, HIGH(NoCode)
    ld [$DA48], a
    call Rewind
Again:
    ldh a, [$FF04]
    and 3
    jr z, GoOn
    dec a
    jr z, GoBack
    dec a
    jr z, Count
    ld a, [$C110]
    and a
    call z, Use
    jr Again
GoOn:
    ld a, [$C110]
    and a
    call z, Next
    jr Again
GoBack:
    call Rewind
    jr Again
Count:
    call Numbers
    jr Again
Rewind:
    ld a, LOW(Table)
    ld [$C100], a
    ld a, HIGH(Table)
    ld [$C101], a
    xor a
    ld [$C110], a
    ret
; Goes on to the next entry. Nothing says how many there are.
Next:
    ld hl, $C100
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    inc hl
    inc hl
    ; behind the last entry comes the first one
    ld a, [hl]
    inc a
    jr z, Rewind
    ld a, l
    ld [$C100], a
    ld a, h
    ld [$C101], a
    ret
Numbers:
    ld a, $47
    ld [$C100], a
    ld a, $FA
    ld [$C101], a
    ld [$C110], a
    ret
Use:
    ld hl, $C100
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld a, [hl+]
    ld h, [hl]
    ld l, a
JumpInTable::
    jp hl
Table:
    dw First, Second, First, Second
    db $FF
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
NoCode::
    ld hl, $C200
    ld [hl], b
    inc hl
    ret
