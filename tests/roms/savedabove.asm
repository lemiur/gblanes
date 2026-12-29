; Registers are saved on the stack while something reads at an address of which nothing is known, or
; while code runs that was not found. These can look at anything, but it is taken for granted that they
; leave alone what others have saved: that is above the return address which they find.
INCLUDE "head.inc"
MACRO unknown ; HL is an address of which nothing is known
    ldh a, [$FF04]
    ld h, a
    ldh a, [$FF05]
    ld l, a
ENDM
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
Again:
    call ForReads
    push bc
    ld bc, 0
    call Reads
    pop bc
    ld bc, 0
    call ForSaves
    call SavesAndReads
    ld bc, 0
    call ForJump
    push bc
    ld bc, 0
    call MayJump
    pop bc
    ld bc, 0
    call ForPop
    push bc
    ld bc, 0
    call MayPop
    pop bc
    ld bc, 0
    jr Again
ForReads:: ; the caller saves it
    ldh a, [$FF06]
    ld b, a
    ret
ForSaves:: ; the routine that reads has saved it itself
    ldh a, [$FF06]
    ld b, a
    ret
ForJump:: ; it is above the return address
    ldh a, [$FF06]
    ld b, a
    ret
ForPop:: ; the return address is gone, so this is what the code finds first
    ldh a, [$FF06]
    ld b, a
    ret
Reads:
    unknown
    ld a, [hl]
    ldh [$FF42], a
    ret
SavesAndReads:
    push bc
    unknown
    ld a, [hl]
    ldh [$FF42], a
    pop bc
    ret
MayJump:
    ld de, 0
    unknown
    and a
    ret z
    jp hl
MayPop:
    pop de
    unknown
    and a
    ld a, d
    jr nz, .away
    push de
    ld de, 0
    ret
.away
    ld de, 0
    jp hl
