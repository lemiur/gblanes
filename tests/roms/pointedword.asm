; Two addresses side by side. Only pointers store the second one as a whole: the code itself never
; stores its two halves right after each other. It changes the lower one alone, though. The jump
; goes through a copy that is read through a pointer as well.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start::
    ld sp, $CFF0
    ld a, 1
    ldh [$FFFF], a
    ld a, HIGH(Whole)
    ld [$C1F3], a
    ld [$C1F1], a
    ld a, LOW(Whole)
    ld [$C1F0], a
Again:
    di
    ldh a, [$FF04]
    and 2
    add $F0
    ld l, a
    ld h, $C1
    ld [hl], LOW(Whole)
    inc hl
    ld [hl], HIGH(Whole)
    call Copy
    ld a, LOW(Changed)
    ld [$C1F2], a
    call Copy
    jr Again
; Which of both addresses it is depends on the timer.
Copy:
    ldh a, [$FF04]
    and 2
    add $F0
    ld l, a
    ld h, $C1
    ld a, [hl+]
    ld d, [hl]
    ld hl, $C300
    ld [hl+], a
    ld [hl], d
    ei
    halt
    nop
    di
    ret
Handler:
    push af
    push hl
    call Go
    pop hl
    pop af
    reti
Go:
    ld a, [$C300]
    ld l, a
    ld a, [$C301]
    ld h, a
Jump::
    jp hl
SECTION "a", ROM0[$310]
Whole::
    ret
SECTION "b", ROM0[$320]
Changed::
    ret
