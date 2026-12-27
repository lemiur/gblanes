; What nobody can see: which of three addresses is one of code, and where the last jump goes.
; Both are kept in a register of the timer, which is off. So a guess takes a picture for code.
; It seems to lead on to real code, on ways that cannot be taken. That says nothing about
; this code, because a picture does not lead anywhere.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ; This branch is real, and nothing else leads behind it.
    ldh a, [$FF04]
    and a
    jr z, .checked
    and a
    jr z, Never
    and a
    jp z, Either
.checked
    ld a, 1
    ldh [$FF05], a
    ld hl, Work
    ldh a, [$FF04]
    and $03
    jr z, .go
    xor a
    ldh [$FF05], a
    ld hl, Picture
    ldh a, [$FF04]
    and $03
    jr z, .go
    ld hl, $3000
.go
    call Show
    ld a, LOW(Hidden)
    ldh [$FF05], a
    ldh a, [$FF05]
    ld l, a
    ld a, HIGH(Hidden)
    ldh [$FF05], a
    ldh a, [$FF05]
    ld h, a
Blind::
    jp hl
Never::
    ld b, 1
    jr Start.checked
Show::
    ldh a, [$FF05]
    and a
    ret z
    jp hl
Work::
    ld b, 2
    ret
; These bytes are a picture.
Picture::
    ldh a, [$FF04]
    and a
    ret z
    and a
    jp z, Hidden
    and a
    jp z, Either
    ret
Hidden::
    ld a, 1
    ld [$C000], a
; Not only the picture leads here, but Start does not either.
Either::
    ld a, 2
    ld [$C001], a
Wait::
    jr Wait
