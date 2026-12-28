; Three jumps in RAM whose addresses certain code fills in. A picture that is taken for code would
; store other addresses there: one that is not known, one of a routine that nobody calls, and
; some where there is no code.
; What the program itself stores stays certain. See `picture.asm`.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $C3
    ld [$C000], a
    ld [$C100], a
    ld [$C200], a
    ld hl, Fourth
    call SetThree
    ld hl, First
    call SetOne
    ld hl, Third
    call SetTwo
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
    call $C000
AfterOne::
    ld hl, Second
    call SetOne
    call $C100
AfterTwo::
    call $C200
AfterThree::
    jr Again
SetOne:
    ld a, l
    ld [$C001], a
    ld a, h
    ld [$C002], a
    ret
SetTwo:
    ld a, l
    ld [$C101], a
    ld a, h
    ld [$C102], a
    ret
SetThree:
    ld a, l
    ld [$C201], a
    ld a, h
    ld [$C202], a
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
    ld [$C001], a
    ldh a, [$FF05]
    ld [$C002], a
    ld a, LOW(Never)
    ld [$C101], a
    ld a, HIGH(Never)
    ld [$C102], a
    ld a, LOW(Nothing)
    ld [$C201], a
    ld a, HIGH(Nothing)
    ld [$C202], a
    ld a, LOW(Nothing + 1)
    ld [$C201], a
    ld a, HIGH(Nothing + 1)
    ld [$C202], a
    ld a, LOW(Nothing + 2)
    ld [$C201], a
    ld a, HIGH(Nothing + 2)
    ld [$C202], a
    ret
SECTION "first", ROM0[$210]
First::
    ld a, 1
    ret
SECTION "second", ROM0[$320]
Second::
    ld a, 2
    ret
SECTION "mixed", ROM0[$220]
Mixed::
    ret
SECTION "third", ROM0[$430]
Third::
    ld a, 3
    ret
SECTION "never", ROM0[$540]
Never::
    ld a, 4
    ret
SECTION "fourth", ROM0[$650]
Fourth::
    ld a, 5
    ret
SECTION "nothing", ROM0[$760]
Nothing:
    db $D3, $D3, $D3, $D3
