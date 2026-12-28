; The same as `tasktable`, but the last byte of the `jr` in front of the second task looks like
; `rst $28`, so the address of the task looks like one that a call returns to. The number of the
; bank goes through a register of the timer, too, so nothing is known about it. But only one bank
; has code at the address of the third task.
DEF LOOKALIKE EQU 1
INCLUDE "tasktable.asm"
