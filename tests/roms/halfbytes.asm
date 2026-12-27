; The RAM built into an MBC2 has 512 cells that only keep the lower four bits of a byte. They
; repeat all the way to $BFFF. What is read in the upper four bits can be anything.
DEF CART_TYPE EQU $06
DEF CART_RAM EQU 0
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $0A
    ld [$0000], a
    ; only half of it comes back
    ld a, $5A
    ld [$A000], a
    xor a
    ld a, [$A000]
    ld [$C000], a
    cp $5A
    jr z, Same
UpperHalf::
    nop
Same:
    ld a, [$A000]
    and $0F
    cp $0A
LowerHalf::
    jp nz, Never
    ; each cell can be used at sixteen addresses, and is not the one next to it
    ld a, 7
    ld [$A001], a
    ld a, $33
    ld [$A200], a
    ld a, [$A000]
    ld [$C001], a
    and $0F
    cp 3
Mirrored::
    jp nz, Never
    ld a, [$BE00]
    and $0F
    cp 3
LastMirror::
    jp nz, Never
    ld a, [$BE01]
    and $0F
    cp 7
Beside::
    jp nz, Never
    ; a word is in two cells, the second of which can be the first one of all
    ld [$A1FF], sp
    ld a, [$A3FF]
    ld l, a
    ld a, [$A400]
    ld h, a
    and $0F
    cp $0F
SecondOfWord::
    jp nz, Never
    ld a, l
    and $0F
    cp $0F
FirstOfWord::
    jp nz, Never
    ld a, h
    cp $DF
    jr z, SameWord
WordIsLost::
    nop
SameWord:
    ; a pointer that walks over all of it
    ld hl, $A000
    ld bc, $2000
Walk:
    ld a, l
    ld [hl+], a
    dec bc
    ld a, b
    or c
    jr nz, Walk
    ld a, [$A123]
    ld [$C002], a
    and $0F
    cp 3
Walked::
    jp nz, Never
    ; a computed address can be another name for a cell
    ld a, 1
    ld [$A001], a
    ld [$A010], a
    ldh a, [$FF04]
    and 7
    ld l, a
    ld h, $A2
    ld [hl], $52
    ld a, [$A001]
    and $0F
    cp 1
    jr z, NotHit
Hit::
    nop
NotHit:
    ld a, [$A010]
    and $0F
    cp 1
NextToIt::
    jp nz, Never
    ; it also gives back only half
    ld a, [hl]
    ld b, a
    and $0F
    cp 2
BehindPointer::
    jp nz, Never
    ld a, b
    cp $52
    jr z, SameBehind
HalfBehind::
    nop
SameBehind:
    ; two pointers that are $200 apart
    ld b, $04
    call Twice
    ld hl, $A020
    call Twice
    ; all that is ever stored in a cell: 0 by the loop above, 2 or 9 by the routine
    call Choose
    ld a, [$A040]
    and $0F
    ld l, a
    ld h, $C1
Chosen::
    ld [hl], a
Done:
    jr Done
Never:
    jr Never
Twice:
    ld [hl], 1
    inc h
    inc h
    ld [hl], b
    dec h
    dec h
    ld a, [hl]
    and $0F
    cp 1
    jr z, StillOne
OtherName::
    nop
StillOne:
    ret
Choose:
    ld a, $32
    ld [$A040], a
    ldh a, [$FF04]
    and 1
    ret z
    add $3F
    ld l, a
    ld h, $AA
    ld [hl], $79
    ret
