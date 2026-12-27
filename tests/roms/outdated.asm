; A table of routines is first read one entry too far: the byte that selects the routine is also
; used for something else, and is 3 then. The program checks another byte before it jumps. Only
; code that is found later calls the routine right behind the table, and selects routines with a
; number that nothing limits.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
DEF wKind EQU $C000
DEF wBusy EQU $C001
DEF wHook EQU $C002
Start:
    ld sp, $DFFF
    ld a, LOW(Hook)
    ld [wHook], a
    ld a, HIGH(Hook)
    ld [wHook + 1], a
Again:
    ldh a, [$FF04]
    and 3
    ld [wKind], a
    cp 3
    ld a, 0
    jr nz, .go
    inc a
.go:
    ld [wBusy], a
.next:
    ld a, [wBusy]
    or a
    call z, Dispatch
    call CallHook
    jr .next
CallHook:
    ld a, [wHook]
    ld l, a
    ld a, [wHook + 1]
    ld h, a
    jp hl
Dispatch::
    ld a, [wKind]
    add a, a
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
Jump::
    jp hl
Table:
    dw First, Second, Third
Behind::
    ld [bc], a
    inc bc
    ret
First::
    ld b, 1
    ret
Second::
    ld b, 2
    ret
Third::
    ld b, 3
    ret
Hook::
    ld bc, $C010
    ld a, 5
    call Behind
; The other player sends which of the three comes next.
    ldh a, [$FF01]
    ld b, a
    ldh a, [$FF04]
    add a, b
    ld [wKind], a
    ret
SECTION "no code", ROM0[$302]
Never::
    ld b, 4
    ret
