; Two tasks take turns, and both store an address in the same two cells. After a turn of the
; other task `Jump` finds the address of either of them, but never a mixture. At `HalfJump`
; mixtures are right: the second task lets the first one run between the two halves.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CEFF
    ld hl, TaskTwo
    push hl
    ld [$C100], sp
    ld sp, $CFFF
TaskOne:
    ld a, LOW(First)
    ld [$C000], a
    ld a, HIGH(First)
    ld [$C001], a
    ld a, LOW(Third)
    ld [$C002], a
    ld a, HIGH(Third)
    ld [$C003], a
    call Yield
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
Jump::
    jp hl
Next:
    call Half
    jr TaskOne
Half:
    ld a, [$C002]
    ld l, a
    ld a, [$C003]
    ld h, a
HalfJump::
    jp hl
TaskTwo:
    ld a, LOW(Second)
    ld [$C000], a
    ld a, HIGH(Second)
    ld [$C001], a
    ld a, LOW(Fourth)
    ld [$C002], a
    call Yield
    ld a, HIGH(Fourth)
    ld [$C003], a
    call Yield
    jr TaskTwo
; Save the stack pointer of this task and go on with the other one.
Yield:
    ld hl, $C100
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld [$C100], sp
    ld sp, hl
    ret
SECTION "a", ROM0[$210]
First::
    jp Next
SECTION "b", ROM0[$220]
NewLow::
    jp Next
SECTION "c", ROM0[$310]
NewHigh::
    jp Next
SECTION "d", ROM0[$320]
Second::
    jp Next
SECTION "e", ROM0[$410]
Third::
    ret
SECTION "f", ROM0[$420]
LowOfFourth::
    ret
SECTION "g", ROM0[$510]
HighOfFourth::
    ret
SECTION "h", ROM0[$520]
Fourth::
    ret
