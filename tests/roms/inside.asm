; `FarCall` calls a routine in another bank and has pushed the address of its own second half for
; the return. The call is executed because of the loop in it, and that is where it ends. The call
; itself has not returned then: its return address is still on the stack.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FFB8], a
    ld [$2000], a
Again:
    call User
AfterUser::
    jr Again
FarCall:
    ld a, 3
.wait
    dec a
    jr nz, .wait
    ldh a, [$FFB8]
    push af
    ld a, b
    ldh [$FFB8], a
    ld [$2000], a
    ld bc, Back
    push bc
    jp hl
Back:
    pop bc
    ld a, b
    ldh [$FFB8], a
    ld [$2000], a
    ret
SECTION "user", ROMX[$4000], BANK[1]
User:
    ld b, 2
    ld hl, Clear
    call FarCall
AfterCall::
    ld a, 1
    ld [$C000], a
    ret
SECTION "clear", ROMX[$4100], BANK[2]
Clear:
    ld hl, $C100
    ld c, 16
    xor a
.next
    ld [hl+], a
    dec c
    jr nz, .next
    ret
