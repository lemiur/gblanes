; Two bytes that a pointer stores right after each other need not be a word: behind $DFFF comes
; $E000, which is the cell at $C000, and behind $FDFF, which is the one at $DDFF, there is no RAM.
; Each time, one half of an address changes and the other one stays. A handler jumps there.
SECTION "vblank", ROM0[$40]
    jp VBlank
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
    ld a, LOW(First)
    ld [$C000], a
    ld a, HIGH(First)
    ld [$C001], a
    ld a, LOW(Third)
    ld [$DDFF], a
    ld a, HIGH(Third)
    ld [$DE00], a
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    halt
    ; $DFFD or $DFFF
    ldh a, [$FF04]
    or $FD
    ld l, a
    ld h, $DF
    ld [hl], $C7
    inc hl
    ld [hl], LOW(Second)
    ; $FDFD or $FDFF
    ldh a, [$FF04]
    or $FD
    ld l, a
    ld h, $FD
    ld [hl], LOW(Fourth)
    inc hl
    ld [hl], $C7
    jr Again
VBlank:
    push af
    push bc
    push hl
    call AtStart
    call AtEnd
    pop hl
    pop bc
    pop af
    reti
AtStart:
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
JumpAtStart::
    jp hl
AtEnd:
    ld a, [$DDFF]
    ld l, a
    ld a, [$DE00]
    ld h, a
JumpAtEnd::
    jp hl
SECTION "targets", ROM0[$200]
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
Third::
    ld b, 3
    ret
Fourth::
    ld b, 4
    ret
