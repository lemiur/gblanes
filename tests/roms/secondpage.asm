; A script of commands. One of them has a second byte that selects a routine through a table of
; its own, and nothing is known about that byte. It is not known either which bank is selected,
; so all that is known about the targets is their values, not where each of them was read. But
; that table is over where the routine of another command starts.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $01, $01, $00
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
Next:
    ldh a, [$FF04]
    ld l, a
    and 3
    ld [$2000], a
    ldh a, [$FF44]
    ld h, a
    ld a, [hl+]
    push hl
    and 3
    add a, a
    ld h, HIGH(Commands)
    ld l, a
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
Skip:
    pop hl
    jr Next
More:
    pop hl
    ld a, [hl+]
    add a, a
    ld h, HIGH(Others)
    ld l, a
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    jp hl
First::
    ld b, 1
    jr Next
Second::
    ld b, 2
    jr Next
Third::
    ld b, 3
    jr Next
Never::
    ld b, 4
    jr Next

SECTION "commands", ROM0[$300]
Commands:
    dw More, Command, Skip, Command

SECTION "others", ROM0[$400]
Others:
    dw First, Second, Third
Command::
    pop hl
    ld a, [$C000]
    inc a
    ld [$C000], a
    jp Next
    dw Never
    ds 160, $E3

SECTION "other bank", ROMX[$4000], BANK[3]
    db 0
