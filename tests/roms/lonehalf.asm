; An address in two cells. A pointer stores all of it, or that of its neighbor, and then the
; program stores one half again. Now that half belongs to the other one from the pointer.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start::
    ld sp, $CFF0
    ld a, LOW(First)
    ld [$C100], a
    ld [$C110], a
    ld a, HIGH(First)
    ld [$C101], a
    ld [$C111], a
    ld a, 1
    ldh [$FFFF], a
Again:
    ei
    halt
    nop
    di
    ldh a, [$FF04]
    and 2
    ld l, a
    ld h, $C1
    ld [hl], LOW(Second)
    inc hl
    ld [hl], HIGH(Second)
    ld a, HIGH(NewHigh)
    ld [$C101], a
    ldh a, [$FF04]
    and 2
    add $10
    ld l, a
    ld h, $C1
    ld [hl], LOW(Second)
    inc hl
    ld [hl], HIGH(Second)
    ld a, LOW(NewLow)
    ld [$C110], a
    jr Again
Handler:
    push af
    push hl
    call GoHigh
    call GoLow
    pop hl
    pop af
    reti
GoHigh:
    ld a, [$C100]
    ld l, a
    ld a, [$C101]
    ld h, a
JumpHigh::
    jp hl
GoLow:
    ld a, [$C110]
    ld l, a
    ld a, [$C111]
    ld h, a
JumpLow::
    jp hl

; Every mixture of the halves is code.
SECTION "a", ROM0[$210]
First::
    ret
SECTION "b", ROM0[$320]
Second::
    ret
SECTION "c", ROM0[$310]
    ret
SECTION "d", ROM0[$220]
    ret
SECTION "e", ROM0[$420]
NewHigh::
    ret
SECTION "f", ROM0[$410]
    ret
SECTION "g", ROM0[$330]
NewLow::
    ret
SECTION "h", ROM0[$230]
    ret
