; Cells that some instruction stores to at an address that is always the same get a name, and so do
; hardware registers. Cells that are only read, or only reached through an index, keep their
; address, and so does a number that is only equal to the address of such a cell.
INCLUDE "head.inc"
Start:
    ld sp, $DFFF
    ; the address is in the instruction
    xor a
Direct::
    ld [$C0A0], a
    ldh [$FFE0], a
Both::
    ld [$C0B0], sp
    ; or in registers, but always the same
Increase::
    ld hl, $C0A5
    inc [hl]
    ld de, $C0A6
    ld [de], a
    ld c, $E5
InHighRam::
    ldh [c], a
    ; only read
OnlyRead::
    ld a, [$C0AA]
    ld [$C0A7], a
    ; one of 256 cells, and one of them read by its address
    ldh a, [$FF04]
    ld l, a
    ld h, $C3
Indexed::
    ld [hl], $55
    ld a, [$C310]
    ; one address in each of two calls
    ld hl, $C0C0
    call Clear
    ld hl, $C0D0
    call Clear
    ld a, [$C0C0]
    ; a loop over several cells
    ld hl, $C400
    ld b, 16
Fill::
    ld [hl+], a
    dec b
    jr nz, Fill
    ld a, [$C400]
    ; hardware registers: written, only read, and through a pointer
    ld a, $91
Screen::
    ldh [$FF40], a
Line::
    ldh a, [$FF44]
Pointer::
    ld hl, $FF40
    res 7, [hl]
    ; the address of a cell, used as one
AsAddress::
    ld de, $FFE0
    ld a, [de]
    ; and the same number for going back by 32
AsDistance::
    ld de, $FFE0
    ld hl, $C500
    add hl, de
    ld [hl], a
    ; it gets there through other registers
Moved::
    ld bc, $C0A0
    ld h, b
    ld l, c
    ld a, [hl]
    ; it is saved while something else is in the registers
Saved::
    ld hl, $C0A0
    push hl
    ld hl, $C501
    ld [hl], a
    pop hl
    ld a, [hl]
    ; the routine uses it
Given::
    ld hl, $C0A5
    call Read
    ; the routine does not touch it
Kept::
    ld hl, $C0A5
    call Nothing
    ld a, [hl]
    ; the routine puts something else there
Replaced::
    ld hl, $C0A5
    call Other
    ld a, [hl]
    ; the same where another way joins right behind the call
Joined::
    ld hl, $C0A5
    call Other
Join::
    ld a, [hl]
    or a
    jr nz, Join
    ; only half of it is left
Changed::
    ld hl, $C0A5
    ld l, $11
    ld a, [hl]
    ; what is behind it is not the cell
Behind::
    ld hl, $C0A5
    inc hl
    ld a, [hl]
Spin::
    jr Spin

Clear::
    xor a
    ld [hl], a
    ret
Read::
    ld a, [hl]
    ret
Nothing::
    ld b, 3
    ret
Other::
    ld hl, $C0A6
    ret
