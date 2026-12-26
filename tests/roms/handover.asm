; What a routine finds in a cell is what the caller has put there, unless a store
; through a pointer has hit it since.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ld [$C000], a
    ld [$C100], a
    ldh a, [$FF04]
    ld l, a
    ld h, $C0
    ld [hl], 5
    call Get
    cp 1
    jr z, StillOne
Overwritten::
    nop
StillOne::
    call GetOther
Other::
    cp 1
    jr nz, NeverOther
    ; What is stored after that is certain again.
    ld a, 2
    ld [$C000], a
    call GetAgain
Again::
    cp 2
    jr nz, NeverAgain
    ; Two calls can find two different values.
    ld [hl], 5
    call GetSlowly
    ld d, a
    ld [hl], 6
    call GetSlowly
    cp d
    jr z, StillSame
Different::
    nop
StillSame::
    jr StillSame
NeverOther::
    jr NeverOther
NeverAgain::
    jr NeverAgain

Get::
    ld a, [$C000]
    ret
GetOther::
    ld a, [$C100]
    ret
GetAgain::
    ld a, [$C000]
    ret
GetSlowly::
    ldh a, [$FF44]
    and 1
    jr z, .even
    nop
.even
    ld a, [$C000]
    ret
