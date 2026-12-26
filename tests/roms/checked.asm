; A script somewhere. Its address was saved in the cartridge, so it can be anywhere. The code
; checks a byte of it before it takes it for the number of a command, but between the check
; and the jump, two paths meet.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $03, $00, $02
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    ld a, $0A
    ld [$0000], a
Next:
    ld hl, $A000
    ld c, [hl]
    inc hl
    ld b, [hl]
    ld a, [bc]
    and $7F
    cp $60
    jr nc, Command
    jr Next
Command:
    sub $60
    cp 5
    jr nc, Next
    add a, a
    push hl
    ld hl, Commands + 1
    add a, l
    ld l, a
    jr nc, Read
    inc h
Read:
    ld a, [hl]
    dec hl
    ld l, [hl]
    ld h, a
    jp hl
SECTION "commands", ROM0[$1FA]
Commands:
    dw First, Second, Third, Fourth, Fifth
First::
    pop hl
    jp Next
Second::
    pop hl
    ld d, 1
    jp Next
Third::
    pop hl
    ld d, 2
    jp Next
Fourth::
    pop hl
    ld d, 3
    jp Next
Fifth::
    pop hl
    ld d, 4
    jp Next
