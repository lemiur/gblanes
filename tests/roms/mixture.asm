; Two bytes that have nothing to do with each other, and that a loop clears. While the first
; button is held, the program takes them for an address, which is a mistake in it. Every high
; byte comes with every low one, so this is no list of addresses, although clearing would
; explain each value that is no code.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Loop:
    call Clear
    ldh a, [$FF04]
    and $01
    add a, $02
    ld [$C090], a
    call Clear
    ldh a, [$FF04]
    and $10
    add a, $10
    ld [$C091], a
    call Clear
    ldh a, [$FF00]
    and $01
    jr nz, Loop
    ld a, [$C090]
    ld h, a
    ld a, [$C091]
    ld l, a
    jp hl
Clear:
    ld hl, $C080
    ldh a, [$FF04]
    and $1F
    inc a
    ld c, a
.more
    ld [hl], $00
    inc hl
    dec c
    jr nz, .more
    ret
SECTION "a", ROM0[$200]
    db $D3
SECTION "b", ROM0[$210]
NoTarget1::
    ret
SECTION "c", ROM0[$220]
NoTarget2::
    ret
SECTION "d", ROM0[$300]
    db $D3
SECTION "e", ROM0[$310]
NoTarget3::
    ret
SECTION "f", ROM0[$320]
NoTarget4::
    ret
