; The index of a table is mixed with the timer in so many ways that they cannot all be tried.
; Whatever comes out, the mask leaves four values. The helper that adds it to the address of
; the table is also called with an address that can be anything. Which bank is selected is not
; known either, but makes no difference. The routine comes back from each target, so the loop
; that calls it goes on.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $01, $01, $00
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ldh a, [$FF04]
    ld [$2000], a
Again:
    ldh a, [$FF04]
    ld h, a
    ldh a, [$FF05]
    ld l, a
    ldh a, [$FF04]
    call AddToHL
    ld a, [hl]
    ldh [$FF80], a
    ld d, 3
    ld e, 7
Turn:
    ld a, d
    cp 2
    jr z, Second
NotSecond::
    ld a, e
    cp 7
Unchanged::
    jr nz, Never
    call Pick
    dec d
    jr nz, Turn
    jr Again
Second::
    dec d
    jr Turn
Never::
    jr Never
Pick:
    ldh a, [$FF04]
REPT 12
    ld c, a
    ldh a, [$FF05]
    bit 0, a
    jr z, .without\@
    xor c
    jr .next\@
.without\@
    ld a, c
.next\@
ENDR
    and 3
    add a, a
    ld hl, Table
    call AddToHL
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
AddToHL:
    add a, l
    ld l, a
    ret nc
    inc h
    ret
Table:
    dw First, Other, Third, Fourth
    ds 4, $D3
First::
    ld c, 1
    ret
    ds 4, $D3
Other::
    ld c, 2
    ret
    ds 4, $D3
Third::
    ld c, 3
    ret
    ds 4, $D3
Fourth::
    ld c, 4
    ret
SECTION "bank2", ROMX[$4000], BANK[2]
    ds 16, $D3
SECTION "bank3", ROMX[$4000], BANK[3]
    ds 16, $D3
