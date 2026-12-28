; A routine that the program calls anyway seems to run into data: the line that it waits for never
; comes, so what follows that call is no code. One entry of the table calls the same routine. It is
; not to blame for that.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    call Shared
.again
    ldh a, [$FF04]
    and 3
    add a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    call Go
    jr .again
Go::
    jp hl
Table:
    dw T0, T1, T2, T3
T0::
    ld a, 1
    ld [$C000], a
    ret
T1::
    call Shared
    ld a, 2
    ld [$C000], a
    ret
T2::
    ld a, 3
    jr Store
T3::
    ld b, 4
    ld a, b
Store::
    ld [$C000], a
    ret
Shared::
    ldh a, [$FF41]
    and 4
    ret z
    ld a, [$C000]
    cp 9
    ret nz
    call Never
    db $D3, $DD, $FC
Never::
    ldh a, [$FF44]
    cp 200
    jr nz, Never
    ret
