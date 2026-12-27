; Addresses in two cells, which an interrupt handler uses as well. If it can come between two
; stores or two reads, the halves of different addresses can end up together.
SECTION "vblank", ROM0[$40]
    jp Handler
INCLUDE "head.inc"

; Store the address \2 at \1, or read what is there.
MACRO put
    ld a, LOW(\2)
    ld [\1], a
    ld a, HIGH(\2)
    ld [\1 + 1], a
ENDM
MACRO get
    ld a, [\1]
    ld l, a
    ld a, [\1 + 1]
    ld h, a
ENDM

SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    put $C000, First
    put $C002, OwnB
    put $C004, OwnC
    put $C006, OwnD
    ld a, 1
    ldh [$FFFF], a
    ei
Again:
    ; The handler jumps there, and can come in the middle of this.
    put $C000, Second
    ; It can store the word while only one half has been read.
    di
    put $C002, OwnB
    ei
    get $C002
    call JumpB
    ; It can store the word while only one half has been stored. That is still so later.
    put $C004, OwnC
    di
    get $C004
    ei
    call JumpC
    ; It can do neither.
    di
    put $C006, OwnD
    ei
    nop
    di
    get $C006
    ei
    call JumpD
    jp Again
Handler:
    push af
    push hl
    get $C000
    call JumpA
    put $C002, HandlerB
    put $C004, HandlerC
    put $C006, HandlerD
    pop hl
    pop af
    reti
JumpA::
    jp hl
JumpB::
    jp hl
JumpC::
    jp hl
JumpD::
    jp hl

SECTION "a", ROM0[$410]
First::
    ret
SECTION "b", ROM0[$520]
Second::
    ret
SECTION "c", ROM0[$430]
OwnB::
    ret
SECTION "d", ROM0[$540]
HandlerB::
    ret
SECTION "e", ROM0[$450]
OwnC::
    ret
SECTION "f", ROM0[$560]
HandlerC::
    ret
SECTION "g", ROM0[$470]
OwnD::
    ret
SECTION "h", ROM0[$580]
HandlerD::
    ret
