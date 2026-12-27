; An address is stored in two cells. A byte goes through a pointer that can hit either of them,
; which is found out only after the jump was worked out for the first time. Nothing else
; changes after that.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ld a, HIGH(Whole)
    ld [$C001], a
    ld a, LOW(Whole)
    ld [$C000], a
    ldh a, [$FF04]
    and $01
    ld l, a
    ld h, $C0
    ld [hl], $04
    call Go
    ldh a, [$FF04]
    and $01
    ld l, a
    ld h, $C0
    nop
    jp Again
Go:
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
Jump::
    jp hl
SECTION "a", ROM0[$204]
LowChanged::
    ret
SECTION "b", ROM0[$210]
Whole::
    ret
SECTION "both", ROM0[$404]
Both::
    ret
SECTION "c", ROM0[$410]
HighChanged::
    ret
