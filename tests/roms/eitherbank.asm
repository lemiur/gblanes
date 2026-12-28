; One way to the jump selects a bank itself, and on the other it depends on the timer. So the first
; is not all that there is, and the banks from the other way are as good.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $1B, $02, $02
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    ld b, a
    ld a, 3
    bit 4, b
    jr z, Selects
    ld a, b
    and 1
    add 4
Selects:
    ld [$2000], a
    ld hl, $4100
    ld de, Again
    push de
Leaves::
    jp hl
MACRO other
SECTION "other\1", ROMX[$4100], BANK[\1]
Other\1::
    ld a, \1
    ldh [$FF80], a
    ret
ENDM
    other 1
    other 2
    other 3
    other 4
    other 5
