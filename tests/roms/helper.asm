; Two helpers work out where to jump: `rst $00` takes the table behind it, and `rst $08` adds
; the index and reads the address. `rst $08` is called from other places as well.
SECTION "rst0", ROM0[$0]
    pop hl
    rst $08
    jp hl
SECTION "rst8", ROM0[$8]
    add a, a
    add a, l
    ld l, a
    jr nc, Read
    inc h
Read:
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ret
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]
    and 1
    ld hl, Numbers
    rst $08
    ld a, h
    ldh [$FF80], a
    ldh a, [$FF04]
    and 1
    ld hl, Others
    rst $08
    ld a, l
    ldh [$FF81], a
    call Jump
    jr Again
Jump:
    ldh a, [$FF04]
    and 3
    rst $00
Targets::
    dw First, Second, Third, Fourth
First::
    ret
Second::
    ld b, 2
    ret
Third::
    ld b, 3
    ret
Fourth::
    ld b, 4
    ret
SECTION "numbers", ROM0[$4F2]
Numbers:
    dw $1234, $5678
SECTION "others", ROM0[$7E8]
Others:
    dw $4321, $8765
