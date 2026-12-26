; A byte of a script chooses one of two tables and is the index into it as well. Where the
; script is was saved in the cartridge, so it can be anywhere.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $03, $00, $02
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $0A
    ld [$0000], a
Next:
    ld hl, $A000
    ld c, [hl]
    inc hl
    ld b, [hl]
    ld a, [bc]
    cp $C0
    jr c, Small
    ld bc, TableB
    and $06
    jr Go
Small:
    cp 3
    jr nc, Next
    add a, a
    ld bc, TableA
Go:
    ld l, a
    ld h, 0
    add hl, bc
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
TableA:
    dw A0, A1, A2
A0::
    ld d, 0
    jr Next
A1::
    ld d, 1
    jr Next
A2::
    ld d, 2
    jr Next
TableB:
    dw B0, B1, B2, B3
B0::
    ld e, 0
    jr Next
B1::
    ld e, 1
    jr Next
B2::
    ld e, 2
    jr Next
B3::
    ld e, 3
    jr Next
