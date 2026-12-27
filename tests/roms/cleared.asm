; The address of a task is kept with its high byte first, in memory that a loop of unknown
; length clears before it is stored again. No interrupt comes in between, so the handler that
; jumps there never sees only half of it. All values that the two cells can have say otherwise,
; but that is no evidence against the address.
SECTION "vblank", ROM0[$40]
    jp VBlank
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    di
    ld sp, $DFFF
    call Reset
    ld a, $01
    ldh [$FFFF], a
    ei
Loop:
    halt
    nop
    ldh a, [$FF00]
    and $01
    jr nz, Loop
    di
    call Reset
    ei
    jr Loop
Reset:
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
    ld a, HIGH(Task)
    ld [$C090], a
    ld a, LOW(Task)
    ld [$C091], a
    ret
VBlank:
    push af
    push hl
    ld a, [$C090]
    ld h, a
    ld a, [$C091]
    ld l, a
    jp hl
SECTION "middle", ROM0[$3400]
    nop
Middle::
    ret
SECTION "task", ROM0[$3446]
Task::
    ld a, $01
    ld [$C000], a
    pop hl
    pop af
    reti
