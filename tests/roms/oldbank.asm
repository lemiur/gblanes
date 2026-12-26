; A bank is selected, and then a routine is called that needs another one. At its end it
; selects the old one again, but takes the number from a register of the hardware. The timer is
; off and keeps what is stored, but nobody can see that here. In most banks there is code at
; that address.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $1B, $02, $02
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 3
    ldh [$FF05], a
    ld [$2000], a
    call Elsewhere
    jp Target
Elsewhere:
    ld a, 2
    ld [$2000], a
    call Work
    ldh a, [$FF05]
    ld [$2000], a
    ret
SECTION "work", ROMX[$4000], BANK[2]
Work::
    ld a, 1
    ldh [$FF81], a
    ret
SECTION "target", ROMX[$4100], BANK[3]
Target::
    ld a, 1
    ldh [$FF80], a
Wait:
    jr Wait
MACRO other
SECTION "other\1", ROMX[$4100], BANK[\1]
Other\1:
    ld a, \1
    ldh [$FF80], a
    jr Other\1
ENDM
    other 1
    other 2
    other 4
    other 5
SECTION "data6", ROMX[$4100], BANK[6]
    ds 16, $D3
SECTION "data7", ROMX[$4100], BANK[7]
    ds 16, $D3
