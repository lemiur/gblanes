; Instructions in RAM whose operands are filled in before each call: with a number, with the
; rows of a table, and with a distance.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, Stub
    ld de, $C000
    ld b, Stub.end - Stub
.copy
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, .copy
Again:
    ldh a, [$FF04]
    and 3
    ld [$C000 + Stub.load - Stub + 1], a
    and 1
    ld c, a
    ld b, 0
    ld hl, Distances
    add hl, bc
    ld a, [hl]
    ld [$C000 + Stub.near - Stub + 1], a
MACRO fill
    ld hl, \1
    add hl, bc
    add hl, bc
    ld a, [hl+]
    ld [$C000 + \2 - Stub + 1], a
    ld a, [hl]
    ld [$C000 + \2 - Stub + 2], a
ENDM
    fill Words, Stub.word
    fill Calls, Stub.call
    fill CallsIf, Stub.callif
    fill JumpsIf, Stub.jumpif
    fill Jumps, Stub.jump
    call $C000
    jr Again
; What is in the operands here is never executed, but `J1` is a real place to jump to.
Stub:
.load
    ld a, $77
    ld [$C100], a
.word
    ld hl, $7777
    ld a, [hl]
    ld [$C101], a
.near
    jr .one
.one
    ld b, 1
    jr .on
.two
    ld b, 2
.on
    ldh a, [$FF04]
    and 4
.call
    call Never
.callif
    call z, Never
.jumpif
    jp nz, Never
.jump
    jp J1
.end
Distances: db Stub.one - Stub.one, Stub.two - Stub.one
Words: dw W1, W2
Calls: dw C1, C2
CallsIf: dw Z1, Z2
JumpsIf: dw N1, N2
Jumps: dw J1, J2
Never:: ld b, 9
    ret
W1: db $12
C1:: ld c, 1
    ret
; The two rows are on different pages, and it is no jump to mix them.
SECTION "first", ROM0[$210]
J1:: ld a, 1
    ret
SECTION "mixed", ROM0[$220]
Mixed:: ld a, 9
    ret
Z1:: ld d, 1
    ret
N1:: ld e, 1
    ret
SECTION "mixed too", ROM0[$310]
MixedToo:: ld a, 9
    ret
W2: db $34
C2:: ld c, 2
    ret
SECTION "second", ROM0[$320]
J2:: ld a, 2
    ret
Z2:: ld d, 2
    ret
N2:: ld e, 2
    ret
