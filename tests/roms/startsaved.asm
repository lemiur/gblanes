; What is enabled is saved in RAM of the cartridge and put back from there, but sometimes it is
; put back although nothing was ever saved. Then there is still what was left when the program ran the last time,
; because the cartridge has a battery. The only number that is ever stored in `IE` is $01, but any
; interrupt can be enabled, such as that of the timer.
DEF CART_TYPE EQU $1B
DEF CART_RAM EQU 2
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "lcd", ROM0[$48]
    reti
SECTION "timer", ROM0[$50]
    jp Timer
SECTION "serial", ROM0[$58]
    reti
SECTION "joypad", ROM0[$60]
    reti
INCLUDE "cart.inc"
MACRO scene ; that switches the screen off and on, and goes on with \1 or \2
    ldh a, [$FF04]
    and a
    jr z, .other\@
    call ScreenOff
    call ScreenOn
    call \1
    ret
.other\@
    call \2
    call ScreenOff
    call ScreenOn
    ret
ENDM
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $0A
    ld [$0000], a
    xor a
    ld [$C001], a
    inc a
    ldh [$FFFF], a
    REPT 24
    call Sometimes          ; it is a long way back to the start
    ENDR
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
Sometimes:
    ldh a, [$FF05]
    and a
    ret z                   ; then nothing is saved
    ldh a, [$FFFF]
    ld [$A000], a
    ret
ScreenOff:
    ldh a, [$FF05]
    and a
    ret z
    ldh a, [$FFFF]
    ld [$A000], a
    and $FE
    ldh [$FFFF], a
.wait
    ldh a, [$FF44]
    sub 150
    jr c, .wait
    xor a
    ldh [$FF40], a
    ret
ScreenOn:
    ld a, [$A000]
    ldh [$FFFF], a
    ld a, [$C001]
    and a
    jr nz, ByTimer
NotYet::
    ret
ByTimer::
    ret
Handler:
    push af
    call Nine
    pop af
    reti
Timer::
    push af
    ld a, 1
    ld [$C001], a
    pop af
    reti
