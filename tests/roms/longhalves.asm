; A routine returns the number of a slot, which can be any number, and it has another way out that
; nobody can follow. The slots are at $A000 and $180 bytes apart, and a product of two bytes
; gives their address. Whatever the number is, there are only 16 of them. The halves of the address
; must not be taken apart, or they reach the code at $C0E0. The store to the slot is behind that code:
; if it could change it, the store itself would not be certain, and then the code would be again.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $1B, $02, $02
    ds $150 - @, 0
DEF wCode EQU $C0E0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $0A
    ld [$0000], a
    xor a
    ldh [$FF07], a
    ldh [$FF05], a
    ld hl, Goes
    ld de, wCode
    ld b, GoesEnd - Goes
Copy:
    ld a, [hl+]
    ld [de], a
    inc de
    dec b
    jr nz, Copy
Again:
    jp wCode
Goes:
    jp Stores
GoesEnd:
Stores::
    call Slot
    ; A * 16 * $18 + $A000
    add a
    add a
    add a
    add a
    ld e, a
    ld d, $18
    call Times
    ld bc, $A000 + $160
    add hl, bc
    ldh a, [$FF04]
StoresIt::
    ld [hl], a
    jr Again
; HL = D * E, one bit of D in each round.
Times:
    ld l, 0
    ld c, 8
    xor a
.bit:
    srl d
    jr nc, .none
    add e
.none:
    rra
    rr l
    dec c
    jr nz, .bit
    ld h, a
    ret
Slot::
    ldh a, [$FF04]
    bit 3, a
    ldh a, [$FF04]
    ret z
    ldh a, [$FF05]
    add LOW(Hidden)
    ld l, a
    ldh a, [$FF05]
    add HIGH(Hidden)
    ld h, a
    jp hl
Hidden:
    ld a, 9
    ret
