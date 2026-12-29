; A routine shows the text behind its call and returns behind that text. Only the bytes of the text
; say how often the loop goes around before it ends: some are letters, others are codes that a table
; of routines is for, and one of those takes two more bytes. Each number of rounds would give another
; place to return to, but only one of them is right.
INCLUDE "head.inc"

SECTION "main", ROM0[$150]

Start:
    ld sp, $DFF0
    call Say
Text:
    db $82, 3, 7
Middle:
    db "EIN-KAHN-AM-KANAL"
Last:
    db $81, "OK", $80
Behind:
    ld a, 1
    ld [$C100], a
Stay:
    jr Stay

Say:
    pop de
    call Show
    push de
Leave:
    ret

Show:
    ld a, [de]
    inc de
    bit 7, a
    jr z, .letter
    and 3
    add a, a
    ld c, a
    ld b, 0
    ld hl, Codes
    add hl, bc
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
.letter:
    call Letter
    jr Show

; Goes to one of two screens. Which one depends on the time, so this cannot simply be executed.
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

Codes:
    dw Finish, Line, Place, Finish

Finish:
    ret

Line:
    ld a, [$C080]
    add a, $20
    ld [$C080], a
    jr Show

Place:
    ld a, [de]
    inc de
    ld b, a
    ld a, [de]
    inc de
    add a, b
    ld [$C080], a
    jr Show
