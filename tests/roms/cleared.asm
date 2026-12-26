; The address of a task is kept with its high byte first, in memory that is also cleared by a
; loop of unknown length. For a moment only half of the address is there. That says nothing
; against the address itself.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    call Clear
    ld a, HIGH(Task)
    ld [$C090], a
    ld a, LOW(Task)
    ld [$C091], a
Loop:
    ldh a, [$FF00]
    and $01
    call z, Clear
    ld a, [$C090]
    ld h, a
    ld a, [$C091]
    ld l, a
    jp hl
Clear:
    ld hl, $C080
    ldh a, [$FF04]
    and $1F
    inc a
    ld c, a
.more
    ld [hl], $00
    inc hl
    dec c
    jr nz, .more
    ret
SECTION "middle", ROM0[$3400]
    nop
Middle::
    ret
SECTION "task", ROM0[$3446]
Task::
    ld a, $01
    ld [$C000], a
    jp Loop
