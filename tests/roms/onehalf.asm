; An address is stored in two cells. After that, a single byte is stored through a pointer
; that can hit either of them, so that only one half of the address changes.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ld a, LOW(Data)
    ld [$C010], a
    ld a, HIGH(Data)
    ld [$C011], a
    ldh a, [$FF04]
    and $03
    add a, $10
    ld l, a
    ld h, $C0
    ld [hl], $03
    ld a, [$C010]
    ld l, a
    ld a, [$C011]
    ld h, a
Use::
    ld a, [hl]
    cp $42
AfterUse::
    jr nz, Other
    jr Again
Other::
    jr Again
SECTION "other", ROM0[$303]
    db $17
SECTION "data", ROM0[$340]
Data:
    db $42
