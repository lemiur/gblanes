; The same as overread.asm, but the table is in a bank of its own.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db $19, $01, $00
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $FFFE
    ld a, 3
    ld [$2100], a
    ; The timer is off and keeps what is stored: 0, 2 or 3. Nobody can see that here.
    ldh a, [$FF04]
    and 3
    cp 1
    jr nz, Used
    xor a
Used:
    ldh [$FF05], a
    ldh a, [$FF05]
    ld e, a
    ld d, 0
    ld hl, Table
    add hl, de
    add hl, de
    add hl, de
    ld e, [hl]
    inc hl
    ld d, [hl]
    inc hl
    ld a, [hl]
    ld [$2100], a
    ld h, d
    ld l, e
    jp hl
    ds 4, $D3
LooksLikeCode::
    ld a, 1
    ldh [$FF80], a
Wait:
    jr Wait
    ds $300, $D3
SECTION "one", ROMX[$4000], BANK[1]
First::
    jp Start
Third::
    jp Start
SECTION "two", ROMX[$4100], BANK[2]
Second::
    jp Start
SECTION "three", ROMX[$4000], BANK[3]
Table:
    dw First
    db 1
    dw 0
    db 0
    dw Second
    db 2
    dw Third
    db 1
TableEnd:
    dw $EBF0
    db $5F
    dw LooksLikeCode
    db 0
    ds $300, $D3
