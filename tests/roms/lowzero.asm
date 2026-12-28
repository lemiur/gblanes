; A routine is copied to memory that was cleared right before. Some of its operands have a byte
; that is zero. That was copied like all others, so it is not a gap that is filled in later. An
; interrupt handler calls the routine, and only knows what is stored there anywhere.
SECTION "serial", ROM0[$58]
    jp Serial
DEF CART_TYPE EQU $01
DEF CART_RAM EQU $00
INCLUDE "cart.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CF80
    call Prepare
    ld a, 8
    ldh [$FFFF], a
    ei
.stop
    halt
    nop
    jr .stop
Serial:
    push af
    push de
    ld e, 2
    call wFar
    ld e, 3
    call wFar
    pop de
    pop af
    reti
; Clears the memory from the end to the front, and then copies from the front.
Prepare:
    ld b, 40
    ld hl, wFar + 39
    xor a
.clear
    ld [hl-], a
    dec b
    jr nz, .clear
    ld de, wFar
    ld hl, Far
.copy
    ld a, [hl+]
    ld [de], a
    inc e
    ld a, l
    cp LOW(Far.end)
    jr nz, .copy
    ret
; Calls $4100 in bank E.
Far:
    ld d, 0
    ld a, e
    add d
    ld [$2000], a
    call $4100
    ld a, 1
    ld [$2000], a
    ret
.end
SECTION "bank 1", ROMX[$4100], BANK[1]
InOne::
    ld a, $11
    ret
SECTION "bank 2", ROMX[$4100], BANK[2]
InTwo::
    ld a, $22
    ret
SECTION "bank 3", ROMX[$4100], BANK[3]
InThree::
    ld a, $33
    ret
SECTION "ram", WRAM0[$C200]
wFar: ds 40
