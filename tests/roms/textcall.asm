; A routine in another bank is nothing but a call with a text behind it. `Show` takes its return
; address from the stack, and where the text ends depends on the text. So what stands behind the call
; says nothing against that routine, also not two bytes $FF in a row. This is the only call of `Show`:
; what it does is not known yet when the target is judged. The bank comes from a cell, so the target is
; only worked out after the pass.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
INCLUDE "cart.inc"
SECTION "show", ROM0[$08]
    jp Show
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 1
    ldh [$FF90], a
    call Far
Again::
    jr Again
Far:
    ldh a, [$FF90]
    ld [$2000], a
    call Message
AfterMessage::
    ret
Show:
    call Prepare
    pop hl
Next:
    ld a, [hl+]
    cp $FE
    jr z, Done
    cp $FF
    jr z, Place
    ld [bc], a
    inc bc
    jr Next
Place::
    ld a, [hl+]
    inc a
    jr z, Next
    ld c, a
    ld b, $C0
    jr Next
Done::
    ret
Prepare:
    ld bc, $C000
    ret
SECTION "far", ROMX[$4000], BANK[1]
Message::
    rst $08
    db $FF, $FF, $D3, $FF, $1C, $87, $88, $89, $8A, $D3, $FF, $0B, $92, $93, $FE
