; To switch the screen off, a program saves which interrupts are enabled, forbids one of them for a
; while, and puts back what it has saved. That happens in many places, also in the handler, so there
; are very many ways that lead to what was saved. But all that is ever stored in `IE` is $05, or
; what was there before without a bit. So there are only two handlers, and what is where the others
; would be is data.
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "lcd", ROM0[$48]
NoLcd::
    db $3E, $01, $C9
SECTION "timer", ROM0[$50]
    jp Timer
SECTION "serial", ROM0[$58]
NoSerial::
    db $3E, $02, $C9
SECTION "joypad", ROM0[$60]
NoJoypad::
    db $3E, $03, $C9
INCLUDE "head.inc"
MACRO scene ; that switches the screen off and on, and goes on with \1 or \2
    ldh a, [$FF04]
    and a
    jr z, .other\@
    call ScreenOff
    call \1
    ret
.other\@
    call \2
    call ScreenOff
    ret
ENDM
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $05
    ldh [$FFFF], a
    ei
Again:
    call One
    call Two
    call Three
    jr Again
One:
    scene Two, Three
Two:
    scene Three, Four
Three:
    scene Four, Five
Four:
    scene Five, Six
Five:
    scene Six, Seven
Six:
    scene Seven, Eight
Seven:
    scene Eight, Nine
Eight:
    scene Nine, Ten
Nine:
    scene Ten, Ten
Ten:
    ld hl, $C000
    inc [hl]
    ret
ScreenOff:
    ldh a, [$FFFF]
    ld [$C002], a
    and $FE
    ldh [$FFFF], a
.wait
    ldh a, [$FF44]
    sub 150
    jr c, .wait
    xor a
    ldh [$FF40], a
    ld a, [$C002]
Restores::
    ldh [$FFFF], a
    ret
Handler:
    push af
    call Nine
    pop af
    reti
Timer:
    push af
    ld a, 1
    ld [$C001], a
    pop af
    reti
