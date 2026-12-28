; Addresses in the switchable part of the ROM, for which the handler also needs the bank. The same
; code stores the first one and its bank. The bank of the second one comes from other code and can
; be 1 or 2. That there is only code at this address in one of them does not say that it is that.
; Other numbers in the same cells are no addresses.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
SECTION "timer", ROM0[$50]
    jp Timer
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [wNumber], a
    ld a, LOW(Known)
    ld [wTo], a
    ld a, HIGH(Known)
    ld [wTo + 1], a
    ld a, 2
    ld [wBank], a
    ld a, 4
    ldh [$FFFF], a
    ei
    halt
    nop
    ld a, LOW(Either)
    ld [wTo], a
    ld a, HIGH(Either)
    ld [wTo + 1], a
    call Choose
    halt
    nop
    ld a, 1
    ld [wNumber], a
    ldh a, [$FF04]
    ld [wTo], a
    ldh a, [$FF44]
    and 7
    ld [wTo + 1], a
.stop
    halt
    nop
    jr .stop
Choose:
    ldh a, [$FF04]
    and 1
    inc a
    ld [wBank], a
    ret
Timer::
    push af
    push hl
    ld a, [wNumber]
    and a
    jr nz, Leave
    ld a, [wBank]
    ld [$2000], a
    ld hl, wTo
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Leave::
    pop hl
    pop af
    reti
SECTION "bank 1", ROMX[$4000], BANK[1]
Wrong::
    jp Leave
    ds 13, $D3
Either::
    jp Leave
SECTION "bank 2", ROMX[$4000], BANK[2]
Known::
    jp Leave
    ds 13, $D3
    db $D3, $DD, $FC
SECTION "ram", WRAM0
wTo: ds 2
wBank: ds 1
wNumber: ds 1
