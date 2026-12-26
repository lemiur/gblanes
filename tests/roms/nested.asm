; A table for `rst $00`, and the first code behind it uses `rst $00` with a table again.
; The bytes of that one are no code.
SECTION "rst0", ROM0[$0]
    jp Dispatch
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    call Outer
    jr Again
Outer:
    ldh a, [$FF04]
    and 1
    rst $00
    dw ReadsAnother, Second
ReadsAnother::
    ldh a, [$FF04]
    and 1
    rst $00
    dw Third, Fourth
Second::
    ld b, 2
    ret
Dispatch:
    add a, a
    pop hl
    ld e, a
    ld d, 0
    add hl, de
    ld e, [hl]
    inc hl
    ld d, [hl]
    push de
    pop hl
    jp hl
SECTION "third", ROM0[$2D3]
Third::
    ld b, 3
    ret
Fourth::
    ld b, 4
    ret
