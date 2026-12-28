; The stack is where bytes can get lost: in video memory, at the end of high RAM, where it runs into
; the registers, and where the cartridge has no RAM. The program goes on after each call, so the
; return address was there. What was saved with it can be anything.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $9000
    call Copy
    ld a, b
    cp $42
    jr nz, HighRam
InVideoMemory::
HighRam:
    ; There is room for both return addresses, but not for what is pushed on top of them.
    ld sp, $FF84
    call CallsCopy
    ld a, b
    cp $42
    jr z, Never
InRegisters::
    ld sp, $FF86
    call CallsCopy
    ld a, b
    cp $42
InHighRam::
    jr nz, Never
    ld sp, $B000
    call Copy
    ld a, b
    cp $42
    jr nz, Wait
InNothing::
Wait:
    jr Wait
Never::
    jr Wait
    ds 4, $D3
CallsCopy:
    call Copy
    ret
    ds 4, $D3
Copy::
    ld a, $42
    push af
    pop bc
    ret
