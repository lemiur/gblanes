; What a Color program reads from hardware registers is not always what it wrote there.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $143 - @, 0
    db $C0
    ds $150 - @, 0
SECTION "main", ROM0[$150]
Start:
    di
    ld sp, $CFFF
    ; unused bits are 1
    ld a, 2
    ldh [$FF70], a
    ldh a, [$FF70]
    cp 2
WorkBank::
    jr z, Never
    and 7
    cp 2
WorkBankMasked::
    jr nz, Never
    xor a
    ldh [$FF4F], a
    ldh a, [$FF4F]
    and a
VideoBank::
    jr z, Never
    ld a, 5
    ldh [$FF07], a
    ldh a, [$FF07]
    cp $FD
TimerControl::
    jr nz, Never
    ; cannot be read
    ld a, $12
    ldh [$FF52], a
    ldh a, [$FF52]
    inc a
TransferSource::
    jr nz, Never
    ; all bits are there
    ld a, $5A
    ldh [$FF06], a
    ldh a, [$FF06]
    cp $5A
TimerModulo::
    jr nz, Never
    ; writing a color selects the next one
    ld a, $80
    ldh [$FF68], a
    ldh [$FF69], a
    ldh a, [$FF68]
    and $3F
    cp 1
    jr nz, Never
NextColor::
    ; without power, all sound registers are 0
    ld a, $80
    ldh [$FF26], a
    ld a, $77
    ldh [$FF25], a
    xor a
    ldh [$FF26], a
    ldh a, [$FF25]
    and a
    jr nz, Never
SoundIsOff::
    ; the speed changes with `stop`
    ld a, $30
    ldh [$FF00], a
    ld a, 1
    ldh [$FF4D], a
    stop
    ldh a, [$FF4D]
    and $80
    jr z, Never
DoubleSpeed::
    jr DoubleSpeed
Never::
    jr Never
