; The low byte of an address comes from a table. The high byte is always the same: the handler
; takes it from two cells that hold the same whenever it can run. If that is not known, it could be
; nearly anything. Where the low byte was read is no entry of a table of addresses then, and that a
; few of the addresses would do says nothing.
INCLUDE "head.inc"
SECTION "vblank", ROM0[$40]
    jp Handler
DEF wOne EQU $C000
DEF wTwo EQU $C010
SECTION "good", ROM0[$250]
Good::
    ld b, 1
    ret
SECTION "main", ROM0[$300]
Start:
    di
    ld sp, $DFFF
    xor a
    ld [wOne], a
    ld [wTwo], a
    ld a, 1
    ldh [$FFFF], a
Again:
FOR N, 34
    di
    ld a, N * 5
    ld [wOne], a
    ld [wTwo], a
    ei
    nop
    nop
ENDR
    jp Again
Handler:
    push af
    push bc
    push de
    push hl
    call Choose
    pop hl
    pop de
    pop bc
    pop af
    reti
Choose:
    ldh a, [$FF44]
    and 2
    ld e, a
    ld d, 0
    ld hl, Lows
    add hl, de
    ld c, [hl]
    ld a, [wTwo]
    ld b, a
    ld a, [wOne]
    sub b
    add a, HIGH(Good)
    ld h, a
    ld l, c
    jp hl
Lows:
    db LOW(Good), 0, LOW(Good), 0

; This is data.
SECTION "never", ROM0[$750]
Never::
    db $16, $09, $C9
SECTION "rest", ROM0[$800]
    ds $4000 - $800, $D3
