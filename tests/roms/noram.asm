; A cartridge without RAM: what is read from $A000 to $BFFF can be anything, and nothing stays
; that is stored there.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start::
    ld sp, $CFFF
    ld a, 5
    ld [$A001], a
    ld a, [$A001]
    cp 5
    jr z, IsKept
IsLost::
    nop
IsKept:
    ; The same through a pointer.
    ldh a, [$FF04]
    and 3
    ld l, a
    ld h, $A1
    ld [hl], 5
    ld a, [hl]
    cp 5
    jr z, IsBehind
NotBehind::
    nop
IsBehind:
    ; One of the two values that this pointer is made of is from there.
    ld a, 5
    ld [$C100], a
    ldh a, [$FF04]
    and 1
    jr nz, Use
    ld a, [$A000]
    ld [$C100], a
Use:
    call Read
    jr Start
Read:
    ld a, [$C100]
    ld l, a
    ld h, $C2
Pointer::
    ld b, [hl]
    ret
