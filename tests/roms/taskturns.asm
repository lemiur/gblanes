; Task one lets the other one run before it reads an address, and once more between the two
; halves. So it gets the low byte of the first address that task two stores, and the high byte
; of the second one. The stack pointer that `Yield` saves is no longer in its cell when it comes
; back.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CEFF
    ld hl, TaskTwo
    push hl
    ld [$C100], sp
    ld sp, $CFFF
TaskOne:
    ld a, LOW(Own)
    ld [$C000], a
    ld a, HIGH(Own)
    ld [$C001], a
    call Yield
    ld a, [$C000]
    ld [$C005], a
    call Yield
    ld a, [$C005]
    ld l, a
    ld a, [$C001]
    ld h, a
Jump::
    jp hl
TaskTwo:
    ld a, LOW(First)
    ld [$C000], a
    ld a, HIGH(First)
    ld [$C001], a
    call Yield
    ld a, LOW(Second)
    ld [$C000], a
    ld a, HIGH(Second)
    ld [$C001], a
    call Yield
    jr TaskTwo
Yield:
    ld hl, $C100
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld [$C100], sp
    ld sp, hl
    ret
SECTION "a", ROM0[$210]
Own::
    jp TaskOne
SECTION "b", ROM0[$220]
Mixed::
    jp TaskOne
SECTION "c", ROM0[$230]
Second::
    jp TaskOne
SECTION "d", ROM0[$310]
    jp TaskOne
SECTION "e", ROM0[$320]
First::
    jp TaskOne
SECTION "f", ROM0[$330]
    jp TaskOne
