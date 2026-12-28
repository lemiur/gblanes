; Two stores through pointers that can reach the stack, and one that cannot. The first pointer
; comes from RAM and always leads to the return address, so the `ret` goes to `There`. The
; analysis assumes that no program does that, but the summary has to say so.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, LOW($DFFD)
    ld [$C010], a
    ld a, HIGH($DFFD)
    ld [$C011], a
Again:
    call Other
    jr Again
Other:
    ld hl, $C100
    ldh a, [$FF04]
    and 7
    ld l, a
    ld [hl], a
    ld a, [$C010]
    ld l, a
    ld a, [$C011]
    ld h, a
    ld a, LOW(There)
FirstHalf::
    ld [hl+], a
    ld a, HIGH(There)
SecondHalf::
    ld [hl], a
    ret
There:
    jp Again
