; Stack tricks: push+ret as a jump, skipping the caller by dropping its return
; address, and a soft reset from inside a routine.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, PushedTo
    push hl
    ret
PushedTo::
    call Outer
    ld a, 1
    ld [$C000], a
.stop::
    jr .stop
Outer::
    call SkipsCaller
SkippedCode::
    ld a, $EE
    ld [$C001], a
    ret
SkipsCaller::
    ldh a, [$FF00]
    and $0F
    jp z, Start
    pop hl
    ret
