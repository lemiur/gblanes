; The same address in another bank of work RAM is another cell. A store there does not write over what
; a routine has left in the first bank, and is no use of it.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $143 - @, 0
    db $C0
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
Again:
    ld a, 1
    ldh [$FF70], a
    call Stores
    ld a, 2
    ldh [$FF70], a
    xor a
    ld [$D000], a
    ld a, [$D001]
    ldh [$FF42], a
    ld a, 1
    ldh [$FF70], a
    ld a, [$D000]
    ldh [$FF43], a
    jr Again
Stores::
    ldh a, [$FF05]
    ld [$D000], a
    ld [$D001], a
    ld [$D002], a           ; nobody reads this one in any bank
    ret
