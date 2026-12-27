; A call that returns twice, like `setjmp` in C. `Mark` notes its return address and the stack
; pointer, and returns 0. `GoBack` loads both, from deep inside, and returns there with another
; number, like `longjmp`. What was known when the call first returned need not hold then.
INCLUDE "head.inc"
SECTION "main", ROM0[$150]
Start:
    ld sp, $CFFF
    xor a
    ldh [$FF81], a
Again:
    call Middle
    ; Code behind a call of `Mark` can be a routine at the same time.
    ldh a, [$FF81]
    or a
    ld l, 1
    call nz, AlsoCalled
    ld a, 1
    ldh [$FF81], a
    call Third
    or a
    jr z, NotReturned
ReturnsLast::
    ldh a, [$FF04]
NotReturned:
    call First
    ; What the routine returns with depends on the way it went.
    or a
    jr z, Again
ReturnsOther::
    jr Again
First:
    xor a
    ldh [$FF80], a
    ld c, 5
    ld hl, FirstMark
    call Mark
    ld a, l
    or a
    jr z, FirstTime
SecondTime::
    ldh a, [$FF80]
    or a
    jr z, Wrong
CellChanged::
    ld a, c
    cp 5
    jr z, Wrong
RegisterChanged::
    ; Both ways lead through code that sets it to this.
    ld a, e
    cp 3
AlwaysSame::
    jr nz, Wrong
    ld a, 4
    ret
FirstTime:
    inc a
    ldh [$FF80], a
    ldh a, [$FF04]
    rrca
    call c, Leave
    xor a
    ret
Wrong:
    ld a, 5
    ret
Third:
    ld hl, ThirdMark
    call Mark
AlsoCalled:
    push hl
    ld a, l
    or a
    call z, LeaveThird
    pop hl
    ld a, l
    ret
LeaveThird:
    ldh a, [$FF04]
    rrca
    ret c
    ld d, 3
    ld hl, ThirdMark
    call GoBack
    ret
Leave:
    ld d, 1
    ld hl, FirstMark
    call GoBack
    ret
Middle:
    call Second
AfterSecond::
    ret
; Looks at its return address, so it is walked inside its caller. The address stays there.
Second:
    pop hl
    push hl
    ld a, [hl]
    ld hl, SecondMark
    call Mark
    ld a, l
    or a
    ret nz
    ld d, 2
    ld hl, SecondMark
    call GoBack
    ret
Mark:
    pop bc
    ld a, c
    ld [hl+], a
    ld a, b
    ld [hl+], a
    ld d, h
    ld e, l
    ld hl, sp + 0
    ld a, l
    ld [de], a
    inc de
    ld a, h
    ld [de], a
    push bc
    ld l, 0
    ld e, 3
    ret
GoBack:
    ld a, [hl+]
    ld c, a
    ld a, [hl+]
    ld b, a
    ld a, [hl+]
    ld h, [hl]
    ld l, a
    ld sp, hl
    push bc
    ld l, d
    ld e, 3
    ret
SECTION "marks", WRAM0[$C100]
FirstMark:
    ds 4
SecondMark:
    ds 4
ThirdMark:
    ds 4
