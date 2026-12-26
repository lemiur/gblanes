; Work RAM of a Color game. A routine and an interrupt handler select another bank for a
; while. What is in the first one is still there afterwards, apart from what they stored.
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $143 - @, 0
    db $C0
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
    ; not known which
    ldh a, [$FF04]
    and 3
    inc a
    ldh [$FF70], a
    ld a, 5
    ld [$D010], a
    ld [$D020], a
    ld [$D030], a
    call Other
    ld a, [$D010]
    cp 5
Kept::
    jr nz, Never
    ld a, [$D020]
    cp 5
    jr z, NotTheSame
CanBeTheSame::
    nop
NotTheSame::
    xor a
    ldh [$FF90], a
    ld a, 1
    ldh [$FFFF], a
    ei
.wait
    ldh a, [$FF90]
    and a
    jr z, .wait
    ld a, [$D010]
    cp 5
KeptByHandler::
    jr nz, Never
    ld a, [$D030]
    cp 5
    jr z, StillFive
ByHandler::
    nop
StillFive::
    jr StillFive
Never::
    jr Never
Other:
    ldh a, [$FF70]
    push af
    ld a, 2
    ldh [$FF70], a
    ld a, 9
    ld [$D020], a
    pop af
    ldh [$FF70], a
    ret
Handler:
    push af
    push bc
    ldh a, [$FF70]
    and 7
    ld b, a
    ld a, 3
    ldh [$FF70], a
    ld a, 9
    ld [$D030], a
    ld a, b
    ldh [$FF70], a
    ld a, 1
    ldh [$FF90], a
    pop bc
    pop af
    reti
