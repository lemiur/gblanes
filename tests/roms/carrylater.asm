; The same table as in `carrytable`, but an interrupt handler sets the index, and now and then to a
; number that means something else: $4B. With the carry that leads behind the table. In the page
; without it, the same low byte leads to a word in front of the table that points into `Real`.
; The index was read before the ways with and without `inc h` join, so what holds on each of
; them has to be there before the index is replaced by what was stored.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    jp Choice
SECTION "main", ROM0[$150]
Choice:
    push af
    ldh a, [$FF04]
    rrca
    jr c, .big
    and 1
    ld [$C104], a
    jr .done
.big
    rrca
    ld a, $4B
    jr c, .store
    ld a, 2
.store
    ld [$C104], a
.done
    pop af
    reti
Start:
    ld sp, $DFFF
    xor a
    ld [$C104], a
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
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
    dw Wrong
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
Wrong::
    db $0C, $0C ; ld bc, $0C0C
    ld a, 3
    ld [$C000], a
    ret
