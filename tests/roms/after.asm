; A row of addresses behind `rst $08` chooses a routine. The address right behind the row was
; pushed by hand before, so that is where the chosen routine returns to. One of the routines
; selects another bank for a while. What it selects again in the end comes from RAM, so the
; bank is not known any more, but the address is still one in the bank that pushed it.
SECTION "rst8", ROM0[$08]
    add a
    pop hl
    ld e, a
    ld d, 0
    add hl, de
    jp Pick
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db 1
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Pick:
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Start:
    ld sp, $DFFF
    xor a
    ld [$C000], a
Loop:
    ld a, 2
    ldh [$FF8F], a
    ld [$2000], a
    call Choose
    ld a, [$C000]
    inc a
    cp 3
    jr c, .store
    xor a
.store
    ld [$C000], a
    ld a, 1
    ldh [$FF8F], a
    ld [$2000], a
    jr Loop
Away:
    ld a, 1
    ld [$2000], a
    ld a, [Data]
    ld b, a
    ldh a, [$FF8F]
    ld [$2000], a
    ret
SECTION "data", ROMX[$4000], BANK[1]
Data:
    db 7
SECTION "choose", ROMX[$4100], BANK[2]
Choose:
    ld hl, After
    push hl
    ld a, [$C000]
    rst $08
    dw First, Second, Third
After::
    ld a, b
    ld [$C001], a
    ret
First:
    ld b, 1
    ret
Second:
    jp Away
Third:
    ld b, 3
    ret
