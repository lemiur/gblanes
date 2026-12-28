; Two routines in RAM that end with a jump to $0000, with nothing but zeros behind them. When the
; first one is called for the first time, that is where it goes: there is a `ret`. Only then the
; program puts another address there. The second one is called by an interrupt handler. There the
; program does so before it enables the interrupt, so that never goes to $0000. Which of two
; addresses it is depends on the clock.
SECTION "zero", ROM0[$0000]
Zero::
    ret
SECTION "joypad", ROM0[$0060]
    jp Keys
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CF80
    ld c, 64
    ld hl, wOne
    ld a, 0
.clear
    ld [hl+], a
    dec c
    jr nz, .clear
    ld hl, wOne
    ld de, Codes
    ld c, 64
.copy
    ld a, [de]
    ld [hl+], a
    inc e
    dec c
    jr nz, .copy
    ldh a, [$FF04]
    and 8
    add LOW(Known)
    ld [wTwo.to + 1], a
    ld a, HIGH(Known)
    ld [wTwo.to + 2], a
    ld a, $10
    ldh [$FFFF], a
    ei
    halt
    nop
    call wOne
AfterOne::
    ld a, LOW(Later)
    ld [wOne.to + 1], a
    ld a, HIGH(Later)
    ld [wOne.to + 2], a
    call wOne
AfterAll::
    jr AfterAll
Keys:
    push af
    call wTwo
AfterTwo::
    pop af
    reti
Later::
    ld a, 6
    ret
SECTION "known", ROM0[$310]
Known::
    ld a, 5
    ret
    ds 5, $D3
KnownToo::
    ld a, 7
    ret
SECTION "codes", ROM0[$400]
Codes:
    ld a, [wCount]
    inc a
    ld [wCount], a
    jp $0000
    ds 22, 0
    ld a, [wCount]
    dec a
    ld [wCount], a
    jp $0000
    ds 22, 0
SECTION "ram", WRAM0[$C200]
wOne: ds 7
.to: ds 25
wTwo: ds 7
.to: ds 25
wCount: ds 1
