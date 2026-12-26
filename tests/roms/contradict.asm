; Conditions that cannot all hold, although none is the opposite of another, and
; some that only seem to be like that.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ldh a, [$FF04]
    call Limits
    ldh a, [$FF05]
    call Limits
    ldh a, [$FF04]
    call Masked
    ldh a, [$FF05]
    call Masked
    ldh a, [$FF04]
    ld b, a
    ldh a, [$FF05]
    call Both
    call Twice
.stop
    jr .stop
; Below $10, so not above $20.
Limits::
    ld hl, $C000
    cp $10
    ret nc
    ld [hl], $01
    cp $20
    jr c, TooLarge.small
TooLarge::
    ld [hl], $02
.small
    ld a, [hl]
    ld [$C001], a
    ret
; No bits are left that could make it $FF.
Masked::
    and $1F
    cp $FF
    jr nz, AllBits.fine
AllBits::
    ld a, $03
    ld [$C002], a
.fine
    ret
; It takes two conditions together to rule out the third.
Both::
    cp b
    ret nz
    cp $05
    ret nz
    ld a, b
    cp $06
    ret nz
IsSix::
    ld a, $04
    ld [$C003], a
    ret
; The same instruction reads LY twice, inside the same caller: two readings, which
; can differ.
Twice::
    call ReadLine
    db $FF
    cp $90
    ret nz
    call ReadLine
    db $FF
    cp $91
    jr nz, Later.same
Later::
    ld a, $05
    ld [$C004], a
.same
    ret
; Skips the byte after the call, so it is walked inside each caller.
ReadLine::
    pop hl
    inc hl
    push hl
    ldh a, [$FF44]
    ret
