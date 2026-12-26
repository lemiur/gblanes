; Nobody knows how often a loop runs that waits for the hardware. What it counts
; meanwhile is not known either. If it does nothing else, that does not matter.
INCLUDE "head.inc"
SECTION "look", ROM0[$30]
Look:
    ldh a, [$FF41]
    bit 1, a
    jr nz, Look
    ret
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld b, 0
.wait
    inc b
    ldh a, [$FF44]
    cp $90
    jr nz, .wait
    ld a, b
    cp 1
    jr z, Once
Often::
    nop
Once::
    ; The same with a counter in memory.
    xor a
    ld [$C000], a
    ld hl, $C000
.waitmem
    inc [hl]
    ldh a, [$FF44]
    and a
    jr nz, .waitmem
    ld a, [$C000]
    dec a
    jr z, OnceMem
OftenMem::
    nop
OnceMem::
    ; A loop that only waits, in a loop that is followed to its end.
    ld b, 3
    ld c, 0
.three
    ldh a, [$FF44]
    cp $90
    jr nz, .three
    inc c
    dec b
    jr nz, .three
    ld a, c
Three::
    cp 3
    jr nz, NeverOther
    ; And one that counts, in such a loop.
    ld b, 3
    ld c, 0
.count
    inc c
    ldh a, [$FF44]
    cp $90
    jr nz, .count
    dec b
    jr nz, .count
    ld a, c
    cp 3
    jr z, Exactly
More::
    nop
Exactly::
    ; Writing the same again until the screen lets it through is harmless.
    ld hl, $C800
    ld b, 16
.clear
    rst Look
    xor a
    ld [hl], a
    ldh a, [$FF41]
    bit 1, a
    jr nz, .clear
    inc l
    dec b
    jr nz, .clear
    ld a, [$C80F]
    and a
Cleared::
    jr nz, NeverOther
    ; What is left from the round before is not.
    xor a
.last
    ld b, a
    ldh a, [$FF44]
    cp $90
    jr nz, .last
    ld a, b
    and a
    jr z, NoneBefore
OneBefore::
    nop
NoneBefore::
    jr NoneBefore
NeverOther::
    jr NeverOther
