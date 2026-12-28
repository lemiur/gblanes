; Each of these routines returns without carry on one way, and with carry on another that cannot be
; followed to its end, each time for another reason. The timer is off, but that is not known here.
INCLUDE "head.inc"
DEF wCode EQU $C100
DEF wUnseen EQU $C140
MACRO unknown_hl ; HL = \1, but nobody can see that
    ldh a, [$FF05]
    add LOW(\1)
    ld l, a
    ldh a, [$FF05]
    add HIGH(\1)
    ld h, a
ENDM
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF07], a
    ldh [$FF05], a
Again:
    unknown_hl Sets
    call Saves
    jr nc, Second
AfterSaves::
    ldh [$FF80], a
Second:
    unknown_hl Sets
    call Shares
    jr nc, Third
AfterShares::
    ldh [$FF81], a
Third:
    call GoesOn
    jr nc, Fourth
AfterGoesOn::
    ldh [$FF82], a
Fourth:
    call InRam
    jr nc, Fifth
AfterInRam::
    ldh [$FF83], a
Fifth:
    call Picks
    jr nc, Sixth
AfterPicks::
    ldh [$FF84], a
Sixth:
    call Unseen
    jr nc, Last
AfterUnseen::
    ldh [$FF85], a
Last:
    call Points
Stores::
    ld [hl], 1
    jp Again

; What it takes from the stack looks like a register that was saved.
Saves::
    push hl
    ldh a, [$FF04]
    and 1
    jr z, .restores
    ret
.restores:
    pop hl
    and a
    ret

; The same, but both ways share the `ret`.
Shares::
    ldh a, [$FF04]
    and 1
    jr z, .ends
    push hl
.ends:
    and a
    ret

; The call that it makes does not seem to come back.
GoesOn::
    ldh a, [$FF04]
    and 1
    ret z
    call Lost
    scf
    ret
Lost:
    unknown_hl Nothing
    jp hl

; It goes on in RAM, where something was stored that is not known.
InRam::
    ldh a, [$FF05]
    add $37 ; scf
    ld [wCode], a
    ldh a, [$FF05]
    add $C9 ; ret
    ld [wCode + 1], a
    ldh a, [$FF04]
    and 1
    ret z
    jp wCode

; The same, but nothing shows that anything is stored there.
Unseen::
    unknown_hl wUnseen
    ld [hl], $37 ; scf
    inc hl
    ld [hl], $C9 ; ret
    ldh a, [$FF04]
    and 1
    ret z
    jp wUnseen

; One of two places that it jumps to is known.
Picks::
    ld hl, Clears
    ldh a, [$FF04]
    and 1
    jr z, Goes
    unknown_hl Sets
Goes:
    jp hl

; It leaves the address of one of two cells.
Points::
    ld hl, $C010
    ldh a, [$FF04]
    and 1
    ret z
    unknown_hl Elsewhere
    jp hl
Elsewhere:
    ld hl, $C020
    ret

Sets:
    scf
    ret
Clears:
    and a
    ret
Nothing:
    ret
