; The two halves of an address are only ever stored one at a time, through pointers, and other
; code stores whole addresses to the same page. The address made of both halves still counts.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ld h, $C0
    ldh a, [$FF04]
    and $02
    add a, $20
    ld l, a
    ld [hl], $01
    inc hl
    ld [hl], $02
    ldh a, [$FF04]
    and $02
    add a, $10
    ld l, a
    ld [hl], LOW(Data)
    ldh a, [$FF04]
    and $02
    add a, $11
    ld l, a
    ld [hl], HIGH(Data)
    ld a, [$C010]
    ld l, a
    ld a, [$C011]
    ld h, a
Use::
    ld a, [hl]
    ld [$C000], a
    jr Again
SECTION "data", ROM0[$340]
Data:
    db $42
