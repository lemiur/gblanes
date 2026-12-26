; The value of a cell is added to the address of a row of jump instructions. It is always
; a multiple of three, but it comes from the cartridge, so this cannot be seen.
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
    ld a, [$A000]
    ld hl, Row
    add a, l
    ld l, a
    ld a, h
    adc a, 0
    ld h, a
    jp hl
SECTION "row", ROM0[$200]
Row:
    nop
    nop
    nop
    jp First
    jp Second
    jp Third
    jp Fourth
First::
    ld b, 1
    jp Next
Second::
    ld b, 2
    jp Next
Third::
    ld b, 3
    jp Next
Fourth::
    ld b, 4
    jp Next
SECTION "never", ROM0[$2C3]
Never::
    ld b, 5
    jp Next
