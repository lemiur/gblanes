; Addresses of routines in the work RAM of a Color, of which banks 1 to 7 share $D000-$DFFF.
; The program stores them while bank 3 is selected. What a pointer stores has no bank.
SECTION "vblank", ROM0[$40]
    jp ByNumber
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $143 - @, 0
    db $C0
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start::
    di
    ld sp, $CFF0
    ld a, 3
    ldh [$FF70], a
    ld a, 1
    ldh [$FFFF], a
    ; A loop fills both halves with $03, and then a pointer changes one after the other.
    ld hl, $DD00
Fill:
    ld a, 3
    ld [hl+], a
    ld a, l
    or a
    jr nz, Fill
    ; This one stores both halves together, and another pointer changes the lower one.
    ; The handler selects the bank and jumps there.
    ld a, LOW(Whole)
    ld [$D900], a
    ld a, HIGH(Whole)
    ld [$D901], a
    ei
    halt
    nop
    di
    ldh a, [$FF04]
    and 2
    ld l, a
    ld h, $D9
    ld [hl], LOW(Changed)
    ei
    halt
    nop
    di
    ld a, 3
    ldh [$FF70], a
    ld l, 0
Again:
    ld h, $DD
    inc l
    ld [hl], 6
    call ByLoop
    jr Again

ByNumber:
    push af
    push hl
    ld a, 3
    ldh [$FF70], a
    call Go
    pop hl
    pop af
    reti
Go:
    ld a, [$D900]
    ld l, a
    ld a, [$D901]
    ld h, a
JumpByNumber::
    jp hl

ByLoop:
    push hl
    call GoByLoop
    pop hl
    ret
GoByLoop:
    ld a, [$DDFD]
    ld l, a
    ld a, [$DDFE]
    ld h, a
JumpByLoop::
    jp hl

SECTION "three", ROM0[$0303]
NotChanged::
    nop
    nop
    nop
LowChanged::
    ret
SECTION "six", ROM0[$0603]
HighChanged::
    nop
    nop
    nop
BothChanged::
    ret
SECTION "seven", ROM0[$0710]
Whole::
    ret
SECTION "eight", ROM0[$0720]
Changed::
    ret
