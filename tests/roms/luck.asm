; A table of scripts, and each script starts with the address of a routine. Nothing limits the
; index of the table, and what is behind it are no addresses of scripts. So the routines seem to
; be read from anywhere. A few words there look like addresses of code, but most do not.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ldh a, [$FF04]              ; the analyzer does not know what comes back from $FF01
    and 1
    ldh [$FF01], a
    ldh a, [$FF01]
    ld l, a
    ld h, 0
    add hl, hl
    ld de, Scripts
    add hl, de
    ld a, [hl+]
    ld [$C100], a
    ld a, [hl]
    ld [$C101], a
    ldh a, [$FF0F]
    and 8
    jr z, Step
    ldh a, [$FF01]              ; a script from the link cable
    ld [$C100], a
    ldh a, [$FF02]
    ld [$C101], a
Step:
    ld hl, $C100
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    call Jump
    jr Again
Jump::
    jp hl
First::
    ld a, 1
    ld [$C110], a
    ret
Second::
    ld a, 2
    ld [$C110], a
    ret
Never::
    ld a, 3
    ld [$C110], a
    ret
ScriptA:
    dw First
ScriptB:
    dw Second
SECTION "data", ROM0[$400]
Scripts:
    dw ScriptA, ScriptB
FOR N, 254
    dw Data + N * 6
ENDR
Data:
FOR N, 254
    IF N % 5 == 2
        dw Never, $D3D3, $D3D3
    ELSE
        dw $D3D3, $D3D3, $D3D3
    ENDC
ENDR
