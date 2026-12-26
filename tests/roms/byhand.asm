; Return addresses that are put on the stack by hand, and an interrupt handler in
; RAM that is switched off now and then.
INCLUDE "head.inc"
SECTION "stat", ROM0[$48]
    jp $C800
SECTION "low", ROM0[$C0]
; Returns to an address below the header.
Far:
    ld de, .back
    push de
    jp hl
.back::
    ret
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $C3
    ld [$C800], a
    ld a, LOW(Hook)
    ld [$C801], a
    ld a, HIGH(Hook)
    ld [$C802], a
    ld a, 2
    ldh [$FFFF], a
    ei
    ld hl, One
    call Far
AfterFar::
    ldh a, [$FF04]
    and 1
    call Run
AfterRun::
    call Quiet
.wait
    halt
    jr .wait
; Switch the handler off for a while: ei, reti.
Quiet::
    ld a, $FB
    ld [$C800], a
    ld a, $D9
    ld [$C801], a
    halt
    ld a, LOW(Hook)
    ld [$C801], a
    ld a, $C3
    ld [$C800], a
    ret
One:: ld b, 1
    ret
; Do command A. Each command finds a number on the stack and returns to .next.
Run::
    ld hl, .next
    push hl
    ld hl, $C123
    push hl
    add a
    ld e, a
    ld d, 0
    ld hl, Commands
    add hl, de
    ld a, [hl+]
    ld e, a
    ld d, [hl]
    push de
    ret
.next::
    ld a, l
    ld [$C900], a
    ret
Commands: dw Zero, Next
Zero:: pop hl
    ret
Next:: pop hl
    inc hl
    ret
Hook::
    push af
    ld a, 1
    ld [$C901], a
    pop af
    reti
