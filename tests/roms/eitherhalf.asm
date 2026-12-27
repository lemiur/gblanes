; An address is stored in two cells. Then a single byte goes through a pointer that can hit
; either of them, so one half changes and the other one stays. That both change is not possible,
; but the analysis does not know it.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ld a, LOW(Whole)
    ld [$C000], a
    ld a, HIGH(Whole)
    ld [$C001], a
    ldh a, [$FF04]
    and $01
    ld l, a
    ld h, $C0
    ld [hl], $03
    call Go
    jr Again
Go:
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
Jump::
    jp hl
SECTION "a", ROM0[$203]
LowChanged::
    ret
SECTION "b", ROM0[$210]
Whole::
    ret
SECTION "both", ROM0[$303]
Both::
    ret
SECTION "c", ROM0[$310]
HighChanged::
    ret
