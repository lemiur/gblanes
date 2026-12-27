; A pointer goes through a page, one address per round, and each round something jumps to an
; address in that page. So the jump can find it with only one half changed.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start::
    ld sp, $CFF0
    xor a
    ld [$C000], a
    ld a, LOW(Whole)
    ld [$C110], a
    ld a, HIGH(Whole)
    ld [$C111], a
Again:
    ld a, [$C000]
    inc a
    ld [$C000], a
    ld l, a
    ld h, $C1
    ld [hl], 6
    call Go
    ; Stored whole again, so that no other code sees the change.
    ld a, LOW(Whole)
    ld [$C110], a
    ld a, HIGH(Whole)
    ld [$C111], a
    call Fill
    call GoThere
    jr Again
Go:
    ld a, [$C110]
    ld l, a
    ld a, [$C111]
    ld h, a
Jump::
    jp hl

; Nothing looks before this loop has changed both halves of the other address.
Fill:
    ld hl, $C200
.next:
    ld a, 3
    ld [hl+], a
    bit 5, l
    jr z, .next
    ret
GoThere:
    ld a, [$C210]
    ld l, a
    ld a, [$C211]
    ld h, a
JumpAfterLoop::
    jp hl

SECTION "a", ROM0[$0303]
Filled::
    ret
SECTION "b", ROM0[$0409]
Whole::
    ret
SECTION "c", ROM0[$0406]
    ret
SECTION "d", ROM0[$0609]
    ret
SECTION "e", ROM0[$0606]
    ret
