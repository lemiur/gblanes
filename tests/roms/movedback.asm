; Like `farback`, but the caller pushes what the helper needs. The helper takes its return address
; from the stack, then these, and puts the address back where they were. So it does not lie where
; the call has put it, and only the call itself shows in which bank it is.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $01, $01, $00
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ldh a, [$FF04]
    and $80
    or 2
    ldh [$FF80], a
    ld [$2000], a
    jp Caller
; Call the routine whose address and bank were pushed before the call.
FarCall:
    pop hl
    ld a, l
    ld [$C145], a
    ld a, h
    ld [$C146], a
    pop bc
    pop de
    ld hl, $C145
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    push hl
    push af
    push af
    push af
    ld hl, sp + 0
    ld a, c
    ld [hl+], a
    ld a, b
    ld [hl+], a
    ld a, LOW(FarReturn)
    ld [hl+], a
    ld a, HIGH(FarReturn)
    ld [hl+], a
    ldh a, [$FF80]
    ld [hl], a
    ld a, e
    ldh [$FF80], a
    ld [$2000], a
    ret
FarReturn:
    push af
    ld hl, sp + 2
    ld a, [hl]
    ldh [$FF80], a
    ld [$2000], a
    pop af
    inc sp
    inc sp
    ret
SECTION "caller", ROMX[$4000], BANK[2]
Caller:
    ld d, 3
Turn:
    ld a, d
    cp 2
    jr z, Second
NotSecond::
    ld bc, Far
    ld e, 3
    push de
    push bc
    call FarCall
AfterCall::
    ld a, e
    cp 3
Unchanged::
    jr nz, Never
    dec d
    jr nz, Turn
    jr Caller
Second::
    dec d
    jr Turn
Never::
    jr Never
; The same address in another bank is no place where a call returns to.
SECTION "far", ROMX[$4000], BANK[3]
    ds $100, 0
Far::
    ld a, 5
    ldh [$FF81], a
    ret
