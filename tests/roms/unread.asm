; Cells that the two paths leave different, although nothing ever reads them.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld hl, $C010
    ldh a, [$FF44]
    cp $90
    jr z, .other
    ld a, 1
    ld [hl+], a
    ld [hl+], a
    ld [hl], a
    ld a, 7
    ld [$C020], a
    jr .join
.other
    ld a, 2
    ld [hl+], a
    ld [hl+], a
    ld [hl], a
    ld a, 7
    ld [$C020], a
.join
    jr .join
