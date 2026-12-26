; Stores and reads through addresses that are only known from elsewhere.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
    xor a
; A loop in a loop: $400 bytes, from $C7FF down.
    ld hl, $C7FF
    ld c, 4
    ld b, 0
Clear:
    ld [hl-], a
    dec b
    jr nz, Clear
    dec c
    jr nz, Clear
; Two callers, two addresses. What was known about $C900 no longer holds.
    ld a, $11
    ld [$C900], a
    ld hl, $C900
    call Store
    ld hl, $CA00
    call Store
Read:
    ld a, [$C900]
    ld [$CB00], a
; The routine returns behind the text.
    call PutText
Text1: db $3E, $01, $3E, $02, 0
After1:
    call PutText
Text2: db $3E, $03, 0
After2:
; The handler stores somewhere from $C00D to $CFFD, where the return address is.
    ldh a, [$FF04]
    and 1
    call Choose
Back:
    jr Back

Store:
    ldh a, [$FF04]
StoreAt:
    ld [hl], a
    ret

PutText:
    pop de
.next
    ld a, [de]
    inc de
    or a
    jr z, .done
    call Show
    jr .next
.done
    push de
    ret

; Takes a different path every time, so it cannot just be executed.
Show:
    ldh a, [$FF04]
    and 1
    ret z
    ld [$CB01], a
    ret

Choose:
    call Dispatch
    dw Handler0, Handler1

Dispatch:
    add a
    pop hl
    ld e, a
    ld d, 0
    add hl, de
    ld e, [hl]
    inc hl
    ld d, [hl]
    push de
    pop hl
    jp hl

Handler0:
    ldh a, [$FF04]
    ld l, a
    ld h, 0
    add hl, hl
    add hl, hl
    add hl, hl
    add hl, hl
    ld de, $C00D
    add hl, de
    ld [hl], a
    ret
Handler1:
    ret
