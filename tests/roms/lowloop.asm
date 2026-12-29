; Loops that go through a few cells of high RAM and only count the lower half of the address, as
; `ldh [c], a` needs it. A counter says how far they go. If that was not seen, they could reach `IE`,
; and then any interrupt could be enabled.
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "lcd", ROM0[$48]
NoLcd::
    db $3E, $01, $C9
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld c, $80
    ld b, CopiedEnd - Copied
    ld hl, Copied
Copy:
    ld a, [hl+]
Copies::
    ldh [c], a
    inc c
    dec b
    jr nz, Copy
    xor a
    ldh [$FFA0], a
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    ld hl, $FF90
    ld b, 3
More:
    ld a, [hl]
    and a
    jr z, Next
Counts::
    dec [hl]
Next:
    inc l
    dec b
    jr nz, More
    ldh a, [$FFA0]
    and a
TooFar::
    jr nz, Never            ; no loop comes that far
    ldh a, [$FFFF]
    ld [$C000], a
    xor a
    ldh [$FFFF], a
    ld a, [$C000]
    ldh [$FFFF], a
    jr Again
Never::
    jr Never
Handler:
    push af
    ldh a, [$FF04]
    ldh [$FF90], a
    pop af
    reti
Copied:
    db 1, 2, 3, 4
CopiedEnd:
