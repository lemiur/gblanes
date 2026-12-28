; Code in one bank calls code in another one, by a helper that leaves the number of the old
; bank on the stack. The way back selects it and returns. The highest bit of the number is a
; flag that the cartridge ignores, so the number is not known. But the address on the stack
; is, and the call that has put it there is in the bank where control goes on. The helper has
; a loop, so its calls are executed. It also notes who called it.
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
; Call the address in BC in bank E.
FarCall:
    pop hl
    push hl
    ld a, h
    ldh [$FF82], a
    ld a, 5
.wait
    dec a
    jr nz, .wait
    ldh a, [$FF80]
    push af
    ld hl, FarReturn
    push hl
    push bc
    ld a, e
    ldh [$FF80], a
    ld [$2000], a
    ret
FarReturn:
    pop af
    ldh [$FF80], a
    ld [$2000], a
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
