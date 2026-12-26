; Shared header: every test program starts at Start with a tiny ROM.
SECTION "entry", ROM0[$100]
    nop
    jp Start
    ds $150 - @, 0
