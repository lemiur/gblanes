; A routine that looks at its return address is walked inside each caller. What it reads in
; one copy is not what it reads in another.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    call ReadAndSkip
    db 1
    ld b, a
    call ReadAndSkip
    db 2
    cp b
    jr z, SameValue
OtherValue::
    nop
SameValue::
    jr SameValue
; Goes back behind the byte after the call.
ReadAndSkip:
    ldh a, [$FF04]
    pop hl
    inc hl
    push hl
    ret
