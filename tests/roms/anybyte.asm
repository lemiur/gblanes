; A pointer goes through a text, and an interrupt can come between its two halves. So it can
; point anywhere. But the byte that is there only chooses one of the 128 entries of a table, and
; all of these are known. Which bank is selected is not known, but none of them is in one.
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $19, $02, $00
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, LOW(TextA)
    ld [$C000], a
    ld a, HIGH(TextA)
    ld [$C001], a
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    ldh a, [$FF04]
    ld [$2000], a
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
Next:
    ld a, [hl+]
    push hl
    add a, a
    jr c, Skip
    ld h, HIGH(Table)
    ld l, a
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Jump::
    jp hl
Skip:
    pop hl
    jr Next
Handler:
    push af
    ld a, LOW(TextB)
    ld [$C000], a
    ld a, HIGH(TextB)
    ld [$C001], a
    pop af
    reti
R0::
    pop hl
    jr Next
R1::
    pop hl
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jr Next
R2::
    pop hl
    ld a, l
    ld [$C000], a
    ld a, h
    ld [$C001], a
    jr Again
R3::
    pop hl
    jr Again
SECTION "table", ROM0[$300]
Table:
    REPT 32
    dw R0, R1, R2, R3
    ENDR
    ds $100, $D3
SECTION "texta", ROM0[$A10]
TextA:
    db 0, 1
    dw TextB
SECTION "textb", ROM0[$B20]
TextB:
    db 2, 3
SECTION "last", ROMX[$4000], BANK[7]
    db 0
