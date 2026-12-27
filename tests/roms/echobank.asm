; The copy of work RAM on a Color. From $F000 on it is the bank that is selected, as from $D000
; on.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $143 - @, 0
    db $C0
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $CF00
    ld a, 2
    ldh [$FF70], a
    ld a, 5
    ld [$D010], a
    ld [$D020], a
    ld [$F011], a
    ld [$E010], a
    ld a, 3
    ldh [$FF70], a
    ; the third bank
    ld a, 7
    ld [$F010], a
    ld a, [$D010]
    cp 7
Third::
    jp nz, Never
    ldh a, [$FF04]
    and 3
    add $20
    ld l, a
    ld h, $F0
    ld [hl], 7
    ld a, [$D020]
    cp 7
    jr z, ThirdIsHit
ThirdIsNot::
    nop
ThirdIsHit:
    ; behind the pointer there is another cell once another bank is selected
    ld a, 2
    ldh [$FF70], a
    ld a, [hl]
    cp 7
    jr z, SameBehind
OtherBehind::
    nop
SameBehind:
    ; the second bank has kept what it had, and what is not switched is the same as before
    ld a, [$F010]
    cp 5
Second::
    jp nz, Never
    ld a, [$D011]
    cp 5
Beside::
    jp nz, Never
    ld a, [$C010]
    cp 5
Fixed::
    jp nz, Never
    ; a computed address there in the second one
    ld a, 9
    ld [$D030], a
    ld [$D038], a
    ldh a, [$FF04]
    and 7
    add $30
    ld l, a
    ld h, $F0
    ld [hl], 1
    ld a, [$D030]
    cp 9
    jr z, NotHit
Hit::
    nop
NotHit:
    ld a, [$D038]
    cp 9
NextToIt::
    jp nz, Never
    ; all that is ever stored in the cells from $D040 to $D043
    ldh a, [$FF04]
    and 3
    add $40
    ld l, a
    ld h, $F0
    ld a, l
    and 1
    add $64
    ld [hl], a
    ldh a, [$FF04]
    and 3
    add $40
    ld l, a
    ld h, $D0
    ld a, [hl]
    ld l, a
    ld h, $C2
Number::
    ld [hl], a
    ; a word can end in the bank that is selected: $C345 or $C4C3
    ld a, $45
    ld [$CFFE], a
    ld a, $C3
    ld [$CFFF], a
    ld a, $C4
    ld [$D000], a
    ldh a, [$FF04]
    and 1
    add $FE
    ld l, a
    ld h, $EF
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Word::
    ld [hl], 7
Done:
    jr Done
Never:
    jr Never
