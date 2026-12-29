; A far call leaves an address and its bank in three cells and reads them there again. The timer
; handler makes far calls, too, but never while the main program is between the two: a flag says so.
; So each address only goes with the bank that is stored along with it. In the other banks there is
; other code at the same addresses, and nobody jumps there.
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
    xor a
    ld [wBusy], a
    ld a, 4
    ldh [$FFFF], a
    ei
Again:
    ld a, 1
    ld [wBusy], a
    far First
    ld a, 1
    ld [wBusy], a
    far Second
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
    xor a
    ld [wBusy], a
Goes::
    ret
Timer:
    push af
    push hl
    ld a, [wBusy]
    and a
    jr nz, .leave
    far Third
    far Fourth
.leave
    pop hl
    pop af
    reti
MACRO code
SECTION "\1", ROMX[\2], BANK[\3]
\1::
    ld a, \3
    ldh [$FF80], a
    ret
ENDM
    code First, $4100, 2
    code Second, $4200, 2
    code Third, $4300, 3
    code Fourth, $4400, 3
    code WrongFirst, $4100, 3
    code WrongSecond, $4200, 3
    code WrongThird, $4300, 2
    code WrongFourth, $4400, 2
SECTION "ram", WRAM0
wTo: ds 2
wBusy: ds 2
wBank: ds 1
