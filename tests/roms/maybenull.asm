; Two routines store something through a pointer and read it back. The first one gets the
; address of an object or nothing, which is zero. The second one only gets addresses in ROM,
; where nothing is stored.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ldh a, [$FF00]
    ld b, a
    ld hl, $C500
    call InObject
    ld hl, $0000
    call InObject
    ld hl, $2100
    call InRom
    ld hl, $3000
    call InRom
Done:
    jr Done
InObject:
    ld de, $0012
    add hl, de
    ld [hl], b
    inc c
Object::
    ld a, [hl]
    ld [$C000], a
    ret
InRom:
    ld [hl], b
    inc c
Rom::
    ld a, [hl]
    ld [$C001], a
    ret
