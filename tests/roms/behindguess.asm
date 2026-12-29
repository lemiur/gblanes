; The timer handler calls a routine at the start of a bank. The number of the bank comes from a
; cell, and it is always 2. As far as can be seen here, it can also be 1. There is a part of the main
; program at that address, so the handler would run it, and store the addresses that it stores.
; That is only a guess, and no reason to expect these addresses at each far call.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
SECTION "timer", ROM0[$50]
    jp Timer
INCLUDE "cart.inc"
MACRO far
    ld a, BANK(\1)
    ld hl, \1
    call Far
ENDM
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
; The timer is off, so it reads as zero.
    ldh a, [$FF05]
    and 1
    xor 1
    inc a
    ld [wSound], a
    ld a, 1
    ld [$2000], a
    ld a, 4
    ldh [$FFFF], a
    ei
Again:
    call Part
    jr Again
; Goes to HL in bank A. What is called there returns behind the call.
Far:
    ld [wBank], a
    ld a, l
    ld [wTo], a
    ld a, h
    ld [wTo + 1], a
    pop hl
    push hl
    ld a, [wTo]
    ld l, a
    ld a, [wTo + 1]
    ld h, a
    push hl
    ld a, [wBank]
    ld [$2000], a
Goes::
    ret
Back:
    ld a, 1
    ld [$2000], a
    ret
Timer:
    push af
    push hl
    ld a, [wSound]
    ld [$2000], a
    call Sound
    ld a, 1
    ld [$2000], a
    pop hl
    pop af
    reti
SECTION "bank 1", ROMX[$4000], BANK[1]
Part::
    call CallFirst
    jp CallSecond
SECTION "calls", ROM0[$300]
CallFirst:
    far First
    jp Back
CallSecond:
    far Second
    jp Back
SECTION "bank 2", ROMX[$4000], BANK[2]
Sound::
    ld a, 2
    ldh [$FF81], a
    ret
SECTION "first", ROMX[$4100], BANK[3]
First::
    ld a, 3
    ldh [$FF80], a
    ret
SECTION "second", ROMX[$4200], BANK[3]
Second::
    ld a, 4
    ldh [$FF80], a
    ret
SECTION "ram", WRAM0
wTo: ds 2
wSound: ds 2
wBank: ds 1
