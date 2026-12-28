; The bank is always 3, but each time `Elsewhere` takes it from a register of the timer, so every
; jump to a bank is a guess. `Second` takes two of them. `NoCode` takes only one, but its jump into
; the middle of an instruction of `Second` can never be taken. So it says nothing against `Second`.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $1B, $02, $02
    ds $150 - @, 0

SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, 3
    ldh [$FF05], a
    ld [$2000], a
    call Elsewhere
    ldh a, [$FF05]
    cp 3
    jp nz, NoCode
    call Elsewhere
    jp First

Again:
    call Elsewhere
    jp Second

Elsewhere:
    ld a, 2
    ld [$2000], a
    call Work
    ldh a, [$FF05]
    ld [$2000], a
    ret

SECTION "work", ROMX[$4000], BANK[2]
Work:
    ld a, 1
    ldh [$FF81], a
    ret

SECTION "first", ROMX[$4100], BANK[3]
First:
    ld a, 1
    ldh [$FF80], a
    jp Again

SECTION "second", ROMX[$4200], BANK[3]
Second:
    ldh a, [$FF00]
    or a
    db $C2          ; jp nz, Third
Inside:
    dw Third
    jr Second

; Seen from `Inside`, the address of `Third` is a `jr` to this place.
SECTION "inside", ROMX[$424A], BANK[3]
FalseEnd:
    jr FalseEnd

SECTION "third", ROMX[$4418], BANK[3]
Third:
    ld a, 3
    ldh [$FF80], a
    jr Third

SECTION "no code", ROMX[$4300], BANK[3]
NoCode:
    xor a
    jp nz, Inside
.wait
    jr .wait

MACRO other
SECTION "other\1", ROMX[$4100], BANK[\1]
    ds $280, $D3
ENDM
    other 1
    other 4
    other 5
    other 6
    other 7
SECTION "other2", ROMX[$4100], BANK[2]
    ds $280, $D3
