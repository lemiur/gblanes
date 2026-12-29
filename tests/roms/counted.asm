; The first byte of a text says how long it is, and a counter in RAM ends the loop that shows it. So
; each round moves the pointer, but nothing about the pointer says which round is the last. Only the place
; behind the text is right, and the letters are no code.
INCLUDE "head.inc"

SECTION "main", ROM0[$150]

Start:
    ld sp, $DFF0
    call Say
Text:
    db 10, "KAHN-AM-KA"
Behind:
    call Say
Second:
    db 8, "MOND-BEI"
BehindSecond:
    jr Start

Say:
    pop hl
    call Show
Leave:
    jp hl

Show:
    ld a, [hl+]
    ld [$C081], a
.next:
    ld a, [hl+]
    push hl
    call Letter
    pop hl
    ld a, [$C081]
    dec a
    ld [$C081], a
    jr nz, .next
    ret

Letter:
    ld c, a
    ld a, [$C080]
    ld l, a
    ld h, $98
    ldh a, [$FF04]
    rra
    jr c, .second
    ld h, $9C
.second:
    ld [hl], c
    ld a, l
    inc a
    ld [$C080], a
    ret
