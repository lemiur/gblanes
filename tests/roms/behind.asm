; Two tables of routines. The byte that selects the routine is also used for something else, and
; is 40 then. The program checks that before it jumps, but in another byte. The tables end where
; their first routine starts, so what an index of 40 would read there is no entry.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wKind EQU $C000
DEF wBusy EQU $C001
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 3
    jr z, .busy
    dec a
    ld [wKind], a
    xor a
    ld [wBusy], a
    jr .go
.busy:
    ld a, 40
    ld [wKind], a
    ld [wBusy], a
.go:
    call Work
    jr Again
Work:
    call Wait
    ld a, [wBusy]
    or a
    ret nz
    call InPage
    jp Across
Wait:
    ldh a, [$FF44]
    cp $90
    jr nz, Wait
    ret
; The table starts with the page, so the index is the low byte of the slot.
InPage:
    ld a, [wKind]
    add a, a
    ld l, a
    ld h, HIGH(Aligned)
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
; Here there can be a carry, which would lead into the next page.
Across:
    ld a, [wKind]
    add a, a
    add a, LOW(Late)
    ld l, a
    ld h, HIGH(Late)
    jr nc, .same
    inc h
.same:
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl

SECTION "aligned", ROM0[$300]
Aligned:
    dw First, Second, Third
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
Third::
    ld b, 3
    ret
SECTION "in aligned", ROM0[$350]
    dw Never

SECTION "late", ROM0[$4B8]
Late:
    dw Fourth, Fifth, Sixth
Fourth::
    ld b, 4
    ret
Fifth::
    ld b, 5
    ret
Sixth::
    ld b, 6
    ret
SECTION "behind late", ROM0[$508]
    dw Nor

SECTION "no code", ROM0[$600]
Never::
    ld b, 7
    ret
Nor::
    ld b, 8
    ret
