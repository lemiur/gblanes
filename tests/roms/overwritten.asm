; An instruction in RAM that is overwritten with something that is not known, and a store
; with an address that is not known, which could hit code but does not.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
; Copy B bytes from HL to DE.
Copy:
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, Copy
    ret
; 0 in A and B, but that cannot be told from the program: the timer could have moved on.
Unknown:
    ldh [$FF04], a
    ldh a, [$FF04]
    ld b, a
    ldh a, [$FF04]
    xor b
    ret
Start:
    ld sp, $DFFF
    ld hl, Stub
    ld b, Stub.end - Stub
    ld de, $C000
    call Copy
    ld hl, Wait
    ld b, Wait.end - Wait
    ld de, $FF80
    call Copy
Again:
; It is `inc a` in fact.
    call Unknown
    xor $3C
    ld [$C000 + Stub.changed - Stub], a
    ld a, 1
    call $C000
AfterStub::
    ld [$C100], a
; It is [$FF11] in fact, and what is stored there is not known either.
    call Unknown
    add $11
    ld c, a
    cp $24
    jr z, Skip
    ld a, b
Vague::
    ldh [c], a
Skip:
    call $FF80
AfterWait::
    ld a, 1
    ld [$C101], a
    jr Again
Stub:
    push bc
.changed
    dec a
    call Later
    pop bc
    ret
.end
Later:: ld b, 1
    ret
Wait:
    ld a, 3
.loop
    dec a
    jr nz, .loop
    ret
.end
