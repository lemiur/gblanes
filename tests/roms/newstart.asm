; A routine starts the program over with `jp Start`. The start calls something before it loads
; the stack pointer. All the same, it never comes back to that routine, and nobody has left a
; return address on the new stack. The stack is in work RAM that can be switched, and One
; returns while the bank is not known: that says no more after `jp Start` than when the program
; starts for the first time.
SECTION "rst0", ROM0[$0]
    pop hl
    add a, a
    ld e, a
    ld d, 0
    add hl, de
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $143 - @, 0
    db $80                  ; Color
    ds $147 - @, 0
    db $19, $01             ; MBC5, four banks
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    call LcdOff
    ld sp, $DFFF
Main:
    call Check
    ld a, 1
    ld [$2000], a
    ld [$C100], a
    call Act
AfterAct::
    ld a, 2
    ld [$C100], a
    call Other
    ld a, [$C100]
    cp 2
    jr nz, Never            ; Act does not return to where Other does
Fine::
    jr Main
Never::
    jr Never
Check:
    ldh a, [$FF00]
    and $0F
    ret nz
    jp Start
Other:
    ld a, [$FF00]
    ld [$C200], a
    ret
; Which code it runs depends on the bank that its caller has selected.
Act:
    ldh a, [$FF04]
    and 1
    rst $00
    dw One, Two
One::
    call Banked
    call Switch
    ret
Two::
    call Banked
    ret
Switch:
    ld a, [$C200]
    ldh [$FF70], a
    ret
LcdOff:
    xor a
    ldh [$FF40], a
    ret
SECTION "bank1", ROMX[$4000], BANK[1]
Banked::
    ld a, 3
    ldh [$FF42], a
    ret
SECTION "bank2", ROMX[$4000], BANK[2]
    ld a, 4
    ldh [$FF42], a
    ret
SECTION "bank3", ROMX[$4000], BANK[3]
    ld a, 5
    ldh [$FF42], a
    ret
