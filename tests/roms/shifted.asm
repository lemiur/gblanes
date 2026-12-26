; An address is stored in two cells. After that, two bytes are stored through a pointer. They
; can replace the whole address, or land one cell before it and change only its first half.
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
    and $01
    add a, $0F
    ld l, a
    ld h, $C0
    ld [hl], $17
    inc hl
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
SECTION "half", ROM0[$303]
    db $18
SECTION "whole", ROM0[$317]
    db $19
SECTION "data", ROM0[$340]
Data:
    db $42
