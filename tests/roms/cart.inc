; Header for programs on a cartridge with RAM. CART_TYPE and CART_RAM are the values that
; go to $0147 and $0149.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $147 - @, 0
    db CART_TYPE, 0, CART_RAM
    ds $150 - @, 0
