; What is enabled is saved in a cell and put back from there. But something else is stored in that
; cell as well, and nobody knows what: then any interrupt can be enabled.
SECTION "vblank", ROM0[$40]
    reti
SECTION "lcd", ROM0[$48]
Lcd::
    reti
SECTION "timer", ROM0[$50]
    reti
SECTION "serial", ROM0[$58]
    reti
SECTION "joypad", ROM0[$60]
Joypad::
    reti
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    ldh a, [$FFFF]
    ldh [$FF8A], a
    call Sometimes
    xor a
    ldh [$FFFF], a
    ldh a, [$FF8A]
    ldh [$FFFF], a
    jr Again
Sometimes:
    ldh a, [$FF05]
    and a
    ret z
    ldh a, [$FF04]
    ldh [$FF8A], a
    ret
