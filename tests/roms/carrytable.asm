; The usual way to look up a table that need not start at the beginning of a page: the index is
; added to the low byte of its address, and `inc h` follows if that has a carry. So no index leads
; to what lies in front of the table in the same page. There, words are waiting that look like
; addresses of code: they point into the middle of `Real`.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [$C104], a
Again:
    ld hl, $C104
    inc [hl]
    ld a, [hl]
    ld hl, $C105
    add a, [hl]
    ld [hl], a
    ldh a, [$FF00]
    ld [$C105], a
    bit 0, a
    jr nz, .go
    ld a, [$C105]
    ld [$C104], a
.go
    call Choose
    jr Again
Choose:
    ld a, [$C104]
    sla a
    ld hl, Table
    add a, l
    ld l, a
    jr nc, .same
    inc h
.same
    ld a, [hl+]
    ld h, [hl]
    ld l, a
.jump
    jp hl
SECTION "front", ROM0[$301]
Front:
    dw Wrong1, Wrong2, Wrong1, Wrong2, Wrong1, Wrong2
    ds $36B - @, $D3
Table:
    dw First, Second, Third
First::
    ld a, 1
    ld [$C000], a
    ret
Second::
    ld a, 2
    ld [$C000], a
    ret
Third::
    jp Real
SECTION "real", ROM0[$400]
Real:
    db $01
Wrong1::
    db $0C
Wrong2::
    db $0C ; ld bc, $0C0C
    ld a, 3
    ld [$C000], a
    ret
