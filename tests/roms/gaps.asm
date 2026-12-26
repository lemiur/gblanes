; A table with an address and a bank in each entry. The program only stores some of the
; indexes where they can be seen. The others are read from an unknown address.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $03, $01, $02
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $0A
    ld [$0000], a
    xor a
    ld [$C000], a
Next:
    ld a, [$C000]
    call Dispatch
    jr Next
Dispatch:
    ld e, a
    add a, a
    add a, e
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld c, a
    ld a, [hl+]
    ld b, a
    ld a, [hl]
    ld [$2000], a
    ld h, b
    ld l, c
    jp hl
Table:
    dw A0
    db 1
    dw B1
    db 2
    dw A2
    db 1
    dw B3
    db 2
    dw A4
    db 1
    dw B5
    db 2
    dw A6
    db 1
SECTION "bank1", ROMX[$4000], BANK[1]
A0::
    ld a, 2
    ld [$C000], a
    ret
A2::
    ld a, 4
    ld [$C000], a
    ret
A4::
    ld a, 6
    ld [$C000], a
    ret
A6::
    ld a, [$A000]
    ld l, a
    ld a, [$A001]
    ld h, a
    ld a, [hl]
    ld [$C000], a
    ret
SECTION "bank2", ROMX[$4100], BANK[2]
B1::
    ld a, 3
    ld [$C000], a
    ret
B3::
    ld a, 5
    ld [$C000], a
    ret
B5::
    ld a, 0
    ld [$C000], a
    ret
