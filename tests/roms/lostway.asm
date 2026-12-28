; A routine has two ways out. On one it returns without carry. The other goes over a jump to an
; address that nobody can work out: the timer is off, but that is not known here. It returns with
; carry, and with another number in B. So the caller must not take what the first way leaves for
; all that there is.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF07], a
    ldh [$FF05], a
Again:
    ld a, 5
    ldh [$FF80], a
    call Chooses
    jr nc, Clear
Carry::
    ld a, b
    ldh [$FF81], a
Clear::
    ldh a, [$FF80]
    ldh [$FF82], a
    ld a, b
    ldh [$FF83], a
    ; The same, one call further out.
    call Passes
    jr nc, Again
CarryToo::
    ld a, b
    ldh [$FF84], a
    ldh a, [$FF80]
    ldh [$FF85], a
    ; What comes back is also the index into a table. Only the first entry is known to be used.
    ld a, b
    dec a
    add a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Chosen::
    jp hl
First:
    jp Again
Second:
    jp Again
Table:
    dw First, Second
Passes::
    call Chooses
    ret
Chooses::
    ld b, 1
    ld a, 6
    ldh [$FF80], a
    ldh a, [$FF04]
    and 1
    ret z
    ldh a, [$FF05]
    add LOW(Hidden)
    ld l, a
    ldh a, [$FF05]
    add HIGH(Hidden)
    ld h, a
Leaves::
    jp hl
Hidden:
    ld b, 2
    ld a, 7
    ldh [$FF80], a
    scf
    ret
