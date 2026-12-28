; Code in RAM whose instruction has the prefix $CB. The byte after it is computed, so it is not
; always the same bit that is set.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, Stub
    ld de, $C000
    ld b, Stub.end - Stub
.copy
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, .copy
Again:
    ldh a, [$FF04]
    and 7
    rlca
    rlca
    rlca
    or $C7
    ld [$C001], a
    xor a
    call $C000
AfterBit::
    ld [$C100], a
    ld b, a
    jr Again
Stub:
    set 0, a
    ret
.end
