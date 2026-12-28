; Which of three addresses is taken nobody can see: that is kept in a register of the timer, which
; is off. One of them is none of code, so the others are only a guess, and for `Picture` it is
; wrong. It seems to put the stack pointer into ROM, in a bank that nobody knows, and to return
; from there. Whatever a bank holds at that place says nothing about where this program goes.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    call Choose
    jr Start
Choose:
    ld hl, First
    ldh a, [$FF05]
    and a
    jr z, .go
    ld hl, Picture
    dec a
    jr z, .go
    ld hl, $3000
.go
    jp hl
First::
    ret
; These bytes are a picture.
Picture::
    ld a, [$C000]
    ld [$2000], a
    ld sp, $4010
Leaves::
    ret
SECTION "one", ROM0[$300]
Wrong1::
    ld a, 1
    ld [$C001], a
    jp Start
SECTION "two", ROM0[$310]
Wrong2::
    ld a, 2
    ld [$C002], a
    jp Start
SECTION "bank1", ROMX[$4010], BANK[1]
    dw Wrong1
SECTION "bank2", ROMX[$4010], BANK[2]
    dw Wrong2
SECTION "bank3", ROMX[$4010], BANK[3]
    dw $FFFF
