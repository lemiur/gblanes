; Three tasks take turns, each with a stack of its own. `Blink` runs first and adds the other two.
; Where each of them begins is written in a list that is copied to RAM. Nothing proves that the
; copy is still there when `AddTask` reads it: `Say` writes a text to the same page, up to a zero,
; and where the text is cannot be seen, because its address goes through a register of the timer,
; which is off. The tasks also put things on their stacks that are not known.
;
; Bank 2 is selected whenever a task begins, and `Walk` relies on that. But `Blink` sleeps once with
; another bank before it adds the others. So nothing proves which bank a task finds, and the same
; addresses hold code in other banks, too.
DEF CART_TYPE EQU $01
DEF CART_RAM EQU 0
INCLUDE "cart.inc"
DEF TASKS EQU 3
DEF NOBODY EQU $FF
; Afterwards nothing is known about A.
MACRO Hide
    ldh [$FF05], a
    ldh a, [$FF05]
ENDM
SECTION "main", ROM0[$150]
Start:
    di
    ld sp, $D000
    ld bc, Rounds
.nobody
    ld a, NOBODY
    ld [bc], a
    inc c
    ld a, c
    cp LOW(Rounds) + TASKS
    jr c, .nobody
    ld hl, Begin
    ld de, List
.list
    ld a, [de]
    inc de
    ld [hl+], a
    bit 3, l
    jr z, .list
    call Greet
    ld a, BANK(Count)
IF DEF(LOOKALIKE)
    Hide
ENDC
    ld [$2000], a
    ld c, 0
    call AddTask
Main:
    call RunTasks
    ldh a, [$FF04]
    ld [Dice], a
    call Greet
    jr Main

Greet:
    ld a, HIGH(Hello)
    Hide
    ld d, a
    ld a, LOW(Hello)
    Hide
    ld e, a
; Writes the text at DE.
Say:
    ld hl, Line
.letter
    ld a, [de]
    and a
    ret z
    ld [hl], a
    inc l
    inc de
    jr .letter
Hello:
    db "HELLO", 0

; Task C is to run in the next round. The stacks have 64 bytes each, that of task 0 is the last, and
; all are in one page. So of the stack pointer of a task that sleeps, only the low half is kept.
AddTask:
    ld a, c
    rlca
    ld l, a
    ld h, HIGH(Begin)
    ld e, [hl]
    inc hl
    ld d, [hl]
    ld b, c
    inc b
    ld a, LOW(Stacks.end) - 2
.lower
    dec b
    jr z, .there
    sub $40
    jr .lower
.there
    ld b, HIGH(Saved)
    ld [bc], a
    ld l, a
    ld h, HIGH(Stacks)
    ld [hl], e
    inc hl
    ld [hl], d
    ld b, HIGH(Rounds)
    xor a
    ld [bc], a
    ret

; Lets every task run that has slept long enough.
RunTasks:
    ld c, 0
.task
    ld b, HIGH(Rounds)
    ld a, [bc]
    cp NOBODY
    jr z, .done
    and a
    jr z, .run
    dec a
    ld [bc], a
.done
    inc c
    ld a, c
    cp TASKS
    jr c, .task
    ret
.run
    ld a, c
    ldh [Running], a
    ld [Home], sp
    ld b, HIGH(Saved)
    ld a, [bc]
    ld h, HIGH(Stacks)
    ld l, a
    ld sp, hl
.switch
    ret

; The task that calls this goes on after E rounds.
Sleep:
    ldh a, [Running]
    ld c, a
    ld b, HIGH(Rounds)
    ld a, e
    ld [bc], a
    ld hl, sp + 0
    ld b, HIGH(Saved)
    ld a, l
    ld [bc], a
    ld a, [Home + 1]
    ld h, a
    ld a, [Home]
    ld l, a
    ld sp, hl
    ldh a, [Running]
    ld c, a
    jr RunTasks.done

; Sets a mark at BC, one round later.
Mark:
    push bc
    ld a, [Dice]
    ld d, a
    ldh a, [$FF00]
    ld e, a
    push de
    ld e, 1
    call Sleep
    pop de
    pop bc
    ld a, e
    ld [bc], a
    ret

Blink:
IF !DEF(LOOKALIKE)
    ld a, [Dice]
    ld [$2000], a
ENDC
    ld e, 1
    call Sleep
IF !DEF(LOOKALIKE)
    ld a, BANK(Count)
    ld [$2000], a
ENDC
    ld c, 1
    call AddTask
    ld c, 2
    call AddTask
.on
    ld e, 4
    call Sleep
    ld bc, Marks
    call Mark
IF DEF(LOOKALIKE)
    ds $11 - 13, 0
ENDC
    jr .on
Walk:
IF DEF(LOOKALIKE)
    ASSERT LOW(Blink.on - Walk) == $EF
ELSE
    ld a, [Dice]
    rlca
    and 6
    ld c, a
    ld b, 0
    ld hl, Steps
    add hl, bc
    ld a, [hl+]
    ld h, [hl]
    ld l, a
.step
    jp hl
Steps:
    dw North, East, South, West
ENDC
Walked:
    ld e, 2
    call Sleep
    ld bc, Marks + 1
    call Mark
    jr Walked
List:
    dw Blink, Walk, Count
    dw 0

SECTION "count", ROMX[$4000], BANK[2]
    ds 5, $FF
Count:
    ld e, 7
    call Sleep
    ld bc, Marks + 2
    call Mark
    jr Count
IF !DEF(LOOKALIKE)
MACRO Go
    ld hl, Place + \1
    \2 [hl]
    jp Walked
ENDM
North:
    Go 0, dec
East:
    Go 1, inc
South:
    Go 0, inc
West:
    Go 1, dec
; The same places in the other banks.
SECTION "bank 1", ROMX[$4000], BANK[1]
    REPT 40
    inc d
    ENDR
    ret
SECTION "bank 3", ROMX[$4000], BANK[3]
    REPT 48
    dec e
    ENDR
    ret
ELSE
SECTION "bank 3", ROMX, BANK[3]
    db $FF
ENDC

SECTION "rounds", WRAM0[$C300]
Rounds:
    ds TASKS
SECTION "saved", WRAM0[$C400]
Saved:
    ds TASKS
Home:
    ds 2
SECTION "begin", WRAM0[$C500]
Begin:
    ds 8
Line:
    ds 32
SECTION "stacks", WRAM0[$C600]
Stacks:
    ds $40 * TASKS
.end
SECTION "marks", WRAM0[$C700]
Marks:
    ds TASKS
Place:
    ds 2
Dice:
    ds 1
SECTION "running", HRAM[$FF90]
Running:
    ds 1
