; Like `romstack`, but only a guess leads there: the jump goes to one of four places, and one of them
; is no code.
SECTION "nothing", ROM0[$80]
    db $D3
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ldh a, [$FF04]
    and 3
    ld b, a
    add a, $FF
    ld a, 0
    adc a, 0
    ld h, a
    ld a, b
    swap a
    add a, $80
    ld l, a
    jp hl
SECTION "one", ROM0[$190]
    ld sp, Stack.top
InRom::
    call Copy
Behind::
    jr Behind
SECTION "two", ROM0[$1A0]
    jr @
SECTION "three", ROM0[$1B0]
    jr @
SECTION "copy", ROM0[$200]
Copy::
    ld a, $42
    push af
    pop bc
    ret
SECTION "data", ROM0[$300]
Stack:
    dw $99AA, Behind
.top
