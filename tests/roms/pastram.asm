; A routine fills memory. Where it starts and how much it fills are counted apart, so that it seems
; to fill much more than it does, up to the copy of work RAM. The index of a jump table would be hit
; there. It stays known, and the listing says on what that depends.
SECTION "vblank", ROM0[$40]
    jp VBlank
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
    ld hl, $D000
    ld bc, $0E00
    xor a
    call Fill
    ld a, 5
    ld [$C000], a
    xor a
    ld [$C100], a
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    halt
    ldh a, [$FF04]
    and 2
    ld [$C100], a
    ld hl, $DE00
    ld bc, $0020
    ld a, $AF
    call Fill
IsKept::
    ld a, [$C100]
    ld b, a
    ; a pointer that really comes to the first cell of the copy, from $DFFC on
    ldh a, [$FF04]
    and 3
    or $FC
    ld l, a
    ld h, $DF
    inc hl
    ld [hl], 7
IsHit::
    ld a, [$C000]
    ld c, a
    ld a, 5
    ld [$C000], a
    jr Again
Fill:
    ld d, a
.next:
    ld a, d
    ld [hl+], a
    dec bc
    ld a, b
    or c
    jr nz, .next
    ret
VBlank:
    push af
    push bc
    push de
    push hl
    call Use
    pop hl
    pop de
    pop bc
    pop af
    reti
Use:
ReadIndex::
    ld a, [$C100]
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
JumpInTable::
    jp hl
Table:
    dw First, Second
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
