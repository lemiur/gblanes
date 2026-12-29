; Records of 5 bytes: two numbers, a flag, and the address of a routine. The program works out both
; bytes of the address of a record by itself, so the index is in there five times for each of them.
; The routines are right behind the table: it ends where the first one starts. Nothing limits the
; index, because it is that of the timer, which is off. Behind the end, the code would look like more
; of these addresses.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Again:
    ld de, Again
    push de
    ldh a, [$FF05]
    ld e, a
    add a
    add a
    add e
    add LOW(Records)
    ld e, a
    adc HIGH(Records)
    sub e
    ld d, a
    ld a, [de]
    ld [$C001], a
    ld hl, 3
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Goes::
    jp hl
Records:
    db 7, 1, 0
    dw First
    db 9, 1, 1
    dw Second
    db 8, 2, 0
    dw Third
First::
    ld a, [$C001]
    ld [$C010], a
    ld bc, $0201
    ld de, $0203
    ld hl, $0181
    ret
Second::
    ld a, [$C001]
    ld [$C011], a
    ld bc, $0201
    ld de, $0182
    ret
Third::
    ld a, [$C001]
    ld [$C012], a
    ld hl, $0183
    ld de, $0204
    ret
