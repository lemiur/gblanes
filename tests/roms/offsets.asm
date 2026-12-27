; A list of texts is read with an index that nothing limits. The list is over where the first text
; starts. An offset is added to the address of the text, and it is one number in two registers.
; Behind each text is the address of a routine, see scenes.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wText EQU $C000
Start:
    ld sp, $DFFF
    xor a
    ld [wText], a
Again:
    call Play
    ldh a, [$FF04]
    ld [wText], a
    jr Again
Play:
    ldh a, [$FF05]
    rrca
    ld de, $0000
    jr c, Go
    ld de, $0108
Go:
    ld a, [wText]
    add a, a
    ld c, a
    ld b, 0
    ld hl, Texts
    add hl, bc
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    add hl, de
Skip:
    ld a, [hl+]
    cp $FF
    jr nz, Skip
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Jump::
    jp hl

SECTION "list", ROM0[$2FA]
Texts:
    dw T0, T1, T2
T0: db $20, $21, $FF
    dw A0
SECTION "t1", ROM0[$310]
T1: db $20, $FF
    dw A1
SECTION "t2", ROM0[$320]
T2: db $20, $21, $22, $FF
    dw A2
; The same texts with other routines, at the other offset.
SECTION "u0", ROM0[$408]
    db $20, $21, $FF
    dw B0
SECTION "u1", ROM0[$418]
    db $20, $FF
    dw B1
SECTION "u2", ROM0[$428]
    db $20, $21, $22, $FF
    dw B2

SECTION "code", ROM0[$500]
FOR N, 3
A{d:N}::
    ld b, N
    ret
B{d:N}::
    ld c, N
    ret
ENDR
