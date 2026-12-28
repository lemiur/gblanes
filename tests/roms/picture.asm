; Certain code puts eight small routines into RAM. A picture that is taken for code would store
; something over each of them, every time in another way: a byte that is not known, a number,
; with a loop that copies, through a pointer, with the content of another cell, with a routine
; that the program uses itself, and with one that it is in the middle of. None of that happens,
; because nobody executes a picture. In the last one it is the end of a loop.
; See `guessedway.asm` for how the analyzer gets there.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, Direct
    ld de, $FF90
    call Copy
    ld hl, Number
    ld de, $C000
    call Copy
    ld hl, Looped
    ld de, $C100
    call Copy
    ld hl, Pointed
    ld de, $C200
    call Copy
    ld hl, Moved
    ld de, $C300
    call Copy
    ld hl, Handed
    ld de, $C400
    call Copy
    ld hl, Shared
    ld de, $C600
    call Copy
    ld hl, Waiting
    ld de, $C700
    call Copy
    ld b, $C9
    call SetEnd
    call Prepare
    xor a
    ldh [$FF05], a
    ld hl, Work
    ldh a, [$FF04]
    and $03
    jr z, .go
    ld hl, Picture
    ldh a, [$FF04]
    and $03
    jr z, .go
    ld hl, $3000
.go
    call Show
Again:
    call $FF90
AfterDirect::
    call $C000
AfterNumber::
    call $C100
AfterLooped::
    call $C200
AfterPointed::
    call $C300
AfterMoved::
    call $C400
AfterHanded::
    call $C600
AfterShared::
    call $C700
AfterWaiting::
    ldh [$FF80], a
    jr Again
; Eight bytes from `hl` to `de`.
Copy:
    ld c, 8
.next
    ld a, [hl+]
    ld [de], a
    inc de
    dec c
    jr nz, .next
    ret
SetEnd:
    ld a, b
    ld [$C407], a
    ret
; The same call is certain on the way from here, and only a guess from the middle on.
Prepare:
    ld a, $C9
Middle:
    ld hl, $C607
    ld c, 1
CallFill::
    call Fill
    ret
Fill:
    ld [hl+], a
    dec c
    jr nz, Fill
    ret
Show:
    ldh a, [$FF05]
    and a
    ret z
    jp hl
Work:
    ld b, 2
    ret
; These bytes are a picture.
Picture::
    ldh a, [$FF05]
StoreDirect::
    ldh [$FF97], a
    ld a, $D9
StoreNumber::
    ld [$C007], a
    ld hl, Other
    ld de, $C100
CallCopy::
    call Copy
    ldh a, [$FF05]
    and 3
    add 5
    ld l, a
    ld h, $C2
StorePointed::
    ld [hl], $D9
    ld a, [$C500]
StoreMoved::
    ld [$C307], a
    ldh a, [$FF05]
    ld b, a
CallHanded::
    call SetEnd
    ldh a, [$FF05]
CallMiddle::
    call Middle
    ld a, 8
StoreWaiting::
    ld [$C704], a
    ret
Direct:
    ld a, 1
    ld b, 1
    ld c, 1
    inc a
    ret
Number:
    ld a, 2
    ld b, 2
    ld c, 2
    inc a
    ret
Looped:
    ld a, 3
    ld b, 3
    ld c, 3
    inc a
    ret
Pointed:
    ld a, 4
    ld b, 4
    ld c, 4
    inc a
    ret
Moved:
    ld a, 5
    ld b, 5
    ld c, 5
    inc a
    ret
Handed:
    ld a, 6
    ld b, 6
    ld c, 6
    inc a
    ret
Shared:
    ld a, 8
    ld b, 8
    ld c, 8
    inc a
    ret
Waiting:
    ld a, 9
.wait
    dec a
    jr nz, .wait
    ld b, a
    nop
    ret
Other:
    ld a, 7
    ld b, 7
    ld c, 7
    inc a
    reti
