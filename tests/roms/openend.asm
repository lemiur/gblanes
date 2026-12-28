; An interrupt handler that may put another return address on the stack, so its end is not known.
; What it stores counts all the same: the program waits for it.
SECTION "vblank", ROM0[$40]
    jp Handler
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    ld sp, $DFFF
    xor a
    ld [$C100], a
    ld [$C101], a
    ld a, 1
    ldh [$FFFF], a
    ei
Wait::
    ld a, [$C100]
    cp 3
    jr c, Wait
After::
    ld a, 1
    ld [$C102], a
    di
Done:
    jr Done
Handler:
    push af
    push hl
    ld hl, $C100
    inc [hl]
    call Change
    pop hl
    pop af
    reti
Change:
    ld a, [$C101]
    and a
    ret z
    ld hl, sp + 6               ; the return address of the handler
    ld [hl], a
    ret
