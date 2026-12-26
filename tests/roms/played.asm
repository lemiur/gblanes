; Things that playing real games against their listings turned up.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ; The screen can block a store to video memory: what is read back can differ.
    ld a, $55
    ld [$9800], a
    ld a, [$9800]
    cp $55
    jr nz, Blocked
    ; The byte after `stop` is not always zero.
    db $10, $01
    ; Two numbers with two bytes each are compared.
    ld hl, $C000
    ld a, [$FF00+$04]
    ld [hl+], a
    ld a, [$FF00+$05]
    ld [hl], a
    call Compare
    ; A pointer that is stored in two places, and used somewhere else.
    ldh a, [$FF04]
    and 1
    jr z, .other
    ld a, LOW(First)
    ld [$C010], a
    ld a, HIGH(First)
    ld [$C011], a
    jr .go
.other
    ld a, LOW(Second)
    ld [$C010], a
    ld a, HIGH(Second)
    ld [$C011], a
.go
    call Leap
.stop
    jr .stop
Blocked::
    jr Blocked
Compare::
    ld a, [$C000]
    sub $34
    ld a, [$C001]
    sbc $12
    jr nc, Bigger
    ret
Bigger::
    inc b
    ret
Leap::
    ld a, [$C010]
    ld l, a
    ld a, [$C011]
    ld h, a
    jp hl
; Half of one address and half of the other lead to code that never runs.
SECTION "first", ROM0[$320]
First:: ret
SECTION "mixed one", ROM0[$340]
MixedOne:: ret
SECTION "mixed two", ROM0[$420]
MixedTwo:: ret
SECTION "second", ROM0[$440]
Second:: ret
