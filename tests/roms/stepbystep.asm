; A pointer goes through a page one address per round. While its values are collected it seems to go
; on and on. What it stores still belongs to the address that the jump reads: its upper half never
; changes. The bank of the cells is not known after the handler, so the jump asks for all values.
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $143 - @, 0
    db $C0
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start::
    di
    ld sp, $CFF0
    ld a, 3
    ldh [$FF70], a
    ld a, 1
    ldh [$FFFF], a
    ld hl, $DD00
Fill:
    ld a, 3
    ld [hl+], a
    ld a, l
    or a
    jr nz, Fill
    ei
    halt
    nop
    di
    ld l, 0
Again:
    ld h, $DD
    inc l
    ld [hl], 6
    call Go
    jr Again
Go:
    push hl
    call ToAddress
    pop hl
    ret
ToAddress:
    ld a, [$DDFD]
    ld l, a
    ld a, [$DDFE]
    ld h, a
Jump::
    jp hl
Handler:
    push af
    ld a, 3
    ldh [$FF70], a
    pop af
    reti

SECTION "three", ROM0[$0303]
NotChanged::
    nop
    nop
    nop
LowChanged::
    ret
SECTION "six", ROM0[$0603]
HighChanged::
    nop
    nop
    nop
BothChanged::
    ret
