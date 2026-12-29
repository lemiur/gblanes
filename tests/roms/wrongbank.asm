; A table of 16-byte records in bank 3. Its number comes from a routine that has a way out that is not
; known. The program could also select bank 2, but never does: the timer is off, which nobody can see.
; What is at the same address in bank 2 is no table, but one of its slots leads to code. As not all
; numbers are known, nothing says which of the two is the table, so all targets are guesses. The
; second table is the same, but no slot in bank 2 leads to code, so it can only be in bank 3.
INCLUDE "head.inc"
MACRO unknown_hl ; HL = \1, but nobody can see that
    ldh a, [$FF05]
    add LOW(\1)
    ld l, a
    ldh a, [$FF05]
    add HIGH(\1)
    ld h, a
ENDM
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ldh [$FF07], a
    ldh [$FF05], a
Again:
    ld c, 3
    ldh a, [$FF05]
    or a
    jr z, .select
    ld c, 2
.select:
    ld a, c
    ld [$2000], a
    call Reads
    call Sees
    jr Again
; B = a number, from one of the two ways out
Number:
    ldh a, [$FF04]
    and 3
    ld b, a
    ldh a, [$FF04]
    bit 6, a
    ret z
    unknown_hl Hidden
    jp hl
Hidden:
    ld b, 1
    ret
Reads:
    call Number
    ld l, b
    ld h, 0
    add hl, hl
    add hl, hl
    add hl, hl
    add hl, hl
    ld de, Records
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Goes::
    jp hl
Sees:
    call Number
    ld l, b
    ld h, 0
    add hl, hl
    add hl, hl
    add hl, hl
    add hl, hl
    ld de, $5100
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Clear::
    jp hl
Runs::
    ld a, 1
    ldh [$FF80], a
    ret
Jumps::
    ld a, 2
    ldh [$FF80], a
    ret
Walks::
    ld a, 4
    ldh [$FF80], a
    ret
Swims::
    ld a, 5
    ldh [$FF80], a
    ret
False::
    ld a, 3
    ldh [$FF80], a
    ret
SECTION "table", ROMX[$5000], BANK[3]
Records:
    dw Runs
    db "a run, short  "
    dw Jumps
    db "a jump, high  "
    dw Runs
    db "a run, long   "
    dw Jumps
    db "a jump, wide  "
    ds $5100 - @, 0
    dw Walks
    db "a walk, short "
    dw Swims
    db "a swim, wide  "
    dw Walks
    db "a walk, long  "
    dw Swims
    db "a swim, deep  "
SECTION "other", ROMX[$5000], BANK[2]
    dw $FFFF
    ds 14, $FD
    dw False
    ds 14, $FD
    dw $FFFF
    ds 14, $FD
    dw $FFFF
    ds 14, $FD
    ds $5100 - @, $FD
REPT 4
    dw $E000
    ds 14, $FD
ENDR
