; $E000-$FDFF is the RAM from $C000 to $DDFF once more. What is stored at one of the two
; addresses is read at the other one, also if the address is computed.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DEFF
    ; a computed address in the copy
    ld a, 9
    ld [$C104], a
    ld [$C108], a
    ldh a, [$FF04]
    and 7
    ld l, a
    ld h, $E1
    ld [hl], 3
    ld a, [$C104]
    cp 9
    jr z, NotHit
Hit::
    nop
NotHit:
    ld a, [$C108]
    cp 9
Beside::
    jp nz, Never
    ; the other way around
    ld a, 9
    ld [$E204], a
    ld a, l
    ld l, a
    ld h, $C2
    ld [hl], 3
    ld a, [$E204]
    cp 9
    jr z, NotHitThere
HitThere::
    nop
NotHitThere:
    ; two pointers to the same cells
    ld h, $C3
    ld [hl], 1
    ldh a, [$FF04]
    and 7
    ld e, a
    ld d, $E3
    ld a, 2
    ld [de], a
    ld a, [hl]
    cp 1
    jr z, StillOne
OtherName::
    nop
StillOne:
    ; a routine that stores there
    ld a, 9
    ld [$C404], a
    ld [$C504], a
    ld h, $E4
    call Store
    ld a, [$C404]
    cp 9
    jr z, NotByCall
ByCall::
    nop
NotByCall:
    ld a, [$C504]
    cp 9
OtherPage::
    jp nz, Never
    ; what is read at a computed address there: 5, $40 or $42
    ld a, 5
    ld [$C600], a
    ld a, $40
    ld [$C601], a
    ldh a, [$FF04]
    and 1
    ld l, a
    ld h, $E6
    ld a, l
    add a
    add $40
    ld [hl], a
    ldh a, [$FF04]
    and 1
    ld l, a
    ld a, [hl]
    ld l, a
    ld h, $C7
Number::
    ld [hl], a
    ; a word that is stored there: $C934, or $C756 if nothing was. Another one goes on in the
    ; first cell of all.
    ld a, $56
    ld [$C800], a
    ld [$C802], a
    ld a, $C7
    ld [$C801], a
    ld [$C803], a
    ldh a, [$FF04]
    and 2
    ld l, a
    ld h, $E8
    ld [hl], $34
    inc hl
    ld [hl], $C9
    ldh a, [$FF04]
    and 2
    ld l, a
    ld h, $C8
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Word::
    ld [hl], 7
    ld [$DFFF], sp
    ld a, [$C000]
    cp $DE
SecondOfWord::
    jp nz, Never
    ld a, [$DFFF]
    cp $FF
FirstOfWord::
    jp nz, Never
    ; a block that is copied there: all of a length that is known
    ld hl, Block
    ld de, $EA00
    ld b, BlockEnd - Block
Copy:
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, Copy
    ld a, [$CA02]
    cp $13
Copied::
    jp nz, Never
    ; and of one that is not
    ld a, 9
    ld [$CB02], a
    ld [$CB08], a
    ldh a, [$FF04]
    and 7
    inc a
    ld b, a
    ld hl, Block
    ld de, $EB00
CopySome:
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, CopySome
    ld a, [$CB02]
    cp 9
    jr z, NotCopied
MaybeCopied::
    nop
NotCopied:
    ld a, [$CB08]
    cp 9
BehindBlock::
    jp nz, Never
    ; the copy ends right before the sprites
    ld a, 9
    ld [$DDFB], a
    ld [$DDFF], a
    ld [$DE00], a
    ldh a, [$FF04]
    and 3
    add $FC
    ld l, a
    ld h, $FD
Last::
    ld [hl], 3
    ld a, [$DDFF]
    cp 9
    jr z, NotLast
HitLast::
    nop
NotLast:
    ld a, [$DDFB]
    cp 9
BeforeLast::
    jp nz, Never
    ld a, [$DE00]
    cp 9
BehindLast::
    jp nz, Never
    ; nobody knows where this one ends, so the listing says what it does not look at
    ld a, 9
    ld [$CD00], a
    ld hl, $EC00
Walk::
    ldh a, [$FF04]
.store
    ld [hl+], a
    and a
    jr nz, Walk
Assumed::
    ld a, [$CD00]
Done:
    jr Done
Never:
    jr Never
Store:
    ld [hl], 3
    ret
Block:
    db $11, $12, $13, $14, $15, $16, $17, $18
BlockEnd:
