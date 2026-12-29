; What routines leave behind that nobody uses. After a call, a register or a cell can be written over
; before anything reads it. Or it only goes into something that nobody reads either. That a routine
; saves a register and restores it is no use of it, but what is used after that is.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
Again:
    call Unused
    ld a, 5
    ldh [$FF42], a
    call Shared
    ld a, 6
    ldh [$FF43], a
    call Shared
    ldh [$FF47], a          ; only this caller reads it
    ld a, [$C000]
    ldh [$FF48], a
    call Faint
    ld a, b                 ; what comes of B ends in a cell that nobody reads
    add a, 3
    ld c, a
    ld a, c
    ld [$C002], a
    call Pair
    call Saves
    ld a, b
    ldh [$FF49], a
    call Last               ; now it is a routine of its own when Tail jumps there
    call Tail
    ld a, e
    ldh [$FF4A], a
    call Early
    ld a, l
    ldh [$FF4B], a
    call Late               ; this one was walked as a part of Early before
    jr Again
Unused::
    ldh a, [$FF04]
    ld [$C000], a
    ld [$C001], a
    ret
Shared::
    ldh a, [$FF05]
    ret
Faint::
    ldh a, [$FF06]
    ld b, a
    ld hl, $C003
    inc [hl]                ; counts, but nobody looks at the number
    ret
Pair::
    ldh a, [$FF04]
    ld b, a
    ld c, a
    ret
Saves::
    push bc
    ld b, 7
.more
    dec b
    jr nz, .more
    pop bc
    ret
; Tail ends with Last, and what that leaves is used after the call of Tail.
Tail::
    ld d, 1
    jp Last
Last::
    ldh a, [$FF05]
    ld e, a
    ret
Early::
    ld d, 2
    jp Late
Late::
    ldh a, [$FF06]
    ld l, a
    ret
