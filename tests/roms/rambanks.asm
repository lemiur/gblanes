; Cartridge RAM with four banks. What is stored in one bank does not change another, and
; what is behind a pointer is something else once another bank is selected.
DEF CART_TYPE EQU $1B
DEF CART_RAM EQU 3
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $0A
    ld [$0000], a
    ldh a, [$FF04]
    ld l, a
    ld h, $A1
    ld a, 1
    ld [$4000], a
    ld [hl], 5
    ld a, 5
    ld [$A000], a
    ld a, 2
    ld [$4000], a
    ld [hl], 6
    ld a, 6
    ld [$A000], a
    ld a, 1
    ld [$4000], a
    ; behind the pointer there is what was stored first
    ld a, [hl]
    cp 6
    jr z, Never1
BehindPointer::
    nop
    ld a, [$A000]
    cp 5
FirstBank::
    jr nz, Never1
    ; a store in a bank that is not known can be in this one
    ldh a, [$FF04]
    and 3
    ld [$4000], a
    ld a, 7
    ld [$A000], a
    ld a, [$A000]
    cp 7
SameBank::
    jr nz, Never1
    ld a, 1
    ld [$4000], a
    ld a, [$A000]
    cp 5
    jr z, StillFive
MaybeSeven::
    nop
StillFive::
    ; a routine that selects another bank and stores something there
    ld [hl], 5
    call Other
    ld a, [hl]
    cp 9
StoredByCall::
    jr nz, Never1
    ; and one that only selects it
    ld a, 1
    ld [$4000], a
    ld [hl], 5
    call Select
    ld a, [hl]
    cp 5
    jr z, StillThere
ByCall::
    nop
StillThere::
    jr StillThere
Never1::
    jr Never1
Select:
    ld a, 2
    ld [$4000], a
    ret
Other:
    ld a, 3
    ld [$4000], a
    ld a, 9
    ld [hl], a
    ret
