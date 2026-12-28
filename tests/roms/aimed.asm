; Code that is copied to RAM, and a store through a pointer that can lead to its first byte. Both
; store nothing but numbers.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld hl, Code
    ld de, $C000
    ld c, CodeEnd - Code
Copy:
    ld a, [hl+]
    ld [de], a
    inc de
    dec c
    jr nz, Copy
Again:
    call $C000
    jr Again
Hook::
    ldh a, [$FF04]              ; to $C000 or $C100
    and 1
    add a, $C0
    ld h, a
    ld l, 0
    ld [hl], $C3                ; `ld hl, Other` becomes `jp Other`
    ret
Other::
    ld a, 1
    ld [$C200], a
    ret
Code:
    ld hl, Other
    jp Hook
CodeEnd:
