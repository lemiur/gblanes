; The loop ends when B is 3. Nobody ever sets what B is loaded from, so that says nothing about how
; often it runs. The pointer stays in the lower half of its page, which is no simple step.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, [$C0F1]
    ld b, a
    ldh a, [$FF04]
    and 1
    jr z, Go
    ld a, [$C0F2]
    ld b, a
Go:
    ld hl, Table
Again::
    ld a, b
    cp 3
    jr z, Done
    ld a, [hl+]
    ld e, a
    ld a, [hl+]
    ld d, a
    ld a, l
    and $7F
    ld l, a
    push de
JumpByTable::
    ret
    db $D3
Second::
    inc c
Done:
    jr Done
SECTION "table", ROM0[$300]
Table:
    dw Again, Second
    ds 4, $D3
