; Each routine stores something through a pointer and reads it back. Only `Ram` gets what it
; stored. The sound registers have bits that always read as 1, the timer runs, and the last
; pointer comes from a table that is only found once the jump to `Later` is known.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    di
    ld sp, $DFFF
    ld a, $80
    ldh [$FF26], a
    ldh a, [$FF00]
    ld b, a
    ld hl, $FF1C
    call Sound
    ld hl, $FF12
    call Sound
    ld hl, $FF04
    call Timer
    ld hl, $FF05
    call Timer
    ld hl, $FF10
    call Row
    ld hl, $FF1E
    call Stack
    ld hl, $FF14
    call Stack
    ld hl, $C200
    call Ram
    ld hl, $C300
    call Ram
    ld hl, $C400
    call Grows
    ld hl, Table
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Sound:
    ld [hl], b
    inc c
.back
    ld a, [hl]
    ld [$C000], a
    ret
Timer:
    ld [hl], b
    inc c
.back
    ld a, [hl]
    ld [$C001], a
    ret
Row:
    ld c, $08
.next
    ld [hl], b
.back
    ld a, [hl]
    ld [$C002], a
    inc hl
    dec c
    jr nz, .next
    ret
Stack:
    ld [$C010], sp
    ld sp, hl
    push bc
.back
    pop de
    ld a, [$C010]
    ld l, a
    ld a, [$C011]
    ld h, a
    ld sp, hl
    ld a, d
    ld [$C003], a
    ret
Ram:
    ld [hl], b
    inc c
.back
    ld a, [hl]
    ld [$C004], a
    ret
Grows:
    ld [hl], b
    inc c
.back
    ld a, [hl]
    ld [$C005], a
    ret
Table:
    dw Later
SECTION "later", ROM0[$400]
Later:
    ld hl, $FF1C
    call Grows
Done:
    jr Done
