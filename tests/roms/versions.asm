; Different code at the same address in RAM: known from what the caller has just copied, or
; one of two that are chosen before.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
; Copy B bytes from HL to DE.
Copy:
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, Copy
    ret
Start:
    ld sp, $DFFF
Again:
    ld hl, Five
    ld b, Five.end - Five
    ld de, $C000
    call Copy
    call $C000
AfterFive::
    ld [$C100], a
    ld hl, Far
    ld b, Far.end - Far
    ld de, $C000
    call Copy
    call $C000
AfterFar::
    ld [$C101], a
; Two with different instructions.
    ldh a, [$FF04]
    and 1
    jr z, .other
    ld hl, Count
    jr .choose
.other
    ld hl, Jump
.choose
    ld b, 6
    ld de, $C020
    call Copy
    call $C020
; Two that only differ in where they jump.
    ldh a, [$FF04]
    and 2
    jr z, .second
    ld hl, ToThree
    jr .jump
.second
    ld hl, ToFour
.jump
    ld b, 3
    ld de, $C040
    call Copy
    call $C040
    jr Again
Five:
    ld a, 5
    ld c, 6
    ret
.end
Far:
    ld hl, $1234
    jp One
.end
Count:
    ld b, 5
    ld c, 6
    inc b
    ret
Jump:
    ld hl, $1234
    jp Two
ToThree:
    jp Three
ToFour:
    jp Four
One:: ld a, 1
    ret
Two:: ld a, 2
    ret
Three:: ld a, 3
    ret
Four:: ld a, 4
    ret
