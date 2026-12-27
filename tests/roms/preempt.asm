; The handler of the timer switches between two tasks at any time, so also between the two
; halves of an address that both of them store.
SECTION "timer", ROM0[$50]
    jp Switch
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CEFF
    ld hl, TaskTwo
    push hl
    push af
    push bc
    push de
    push hl
    ld [$C100], sp
    ld sp, $CFFF
    ld a, 4
    ldh [$FFFF], a
    ld a, 5
    ldh [$FF07], a
    ei
TaskOne:
    ld a, LOW(First)
    ld [$C000], a
    ld a, HIGH(First)
    ld [$C001], a
    ld b, 200
.wait
    dec b
    jr nz, .wait
    ld a, [$C000]
    ld l, a
    ld a, [$C001]
    ld h, a
Jump::
    jp hl
TaskTwo:
    ld a, LOW(Second)
    ld [$C000], a
    ld a, HIGH(Second)
    ld [$C001], a
    jr TaskTwo
Switch:
    push af
    push bc
    push de
    push hl
    ld hl, $C100
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld [$C100], sp
    ld sp, hl
    pop hl
    pop de
    pop bc
    pop af
    reti
SECTION "a", ROM0[$210]
First::
    jp TaskOne
SECTION "b", ROM0[$320]
Second::
    jp TaskOne
