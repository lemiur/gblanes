# Playing a listing in SameBoy

This checks a listing in two steps, against things that `gblanes` had no part in.

1. `rebuild.py` assembles the text of the listing with
   [RGBDS](https://rgbds.gbdev.io) and compares the ROM with the cartridge. Only
   bytes that the listing does not show as code come from the original. Code of
   bank 0 that runs at `$4000` is assembled apart from the rest.
2. `play` runs the rebuilt ROM in [SameBoy](https://github.com/LIJI32/SameBoy) with
   random buttons. For every instruction it compares what the listing says with what
   happens: new values, the addresses a pointer uses, when a branch is taken, where
   a jump leads. It also lists the code that ran but is missing.

Both read the names of cells and hardware registers from the lines `DEF g_C0A0 EQU $C0A0` at the
top of the listing. Listings without them can be read as well.

## Building

`play` needs GCC, so on Windows it runs in WSL. SameBoy is not part of this
project. `sameboy.patch` adds one hook to it, for the moment an interrupt handler
starts.

    git clone --depth 1 --branch v1.0.5 https://github.com/LIJI32/SameBoy
    git -C SameBoy apply <this folder>/sameboy.patch
    sh build.sh SameBoy <build folder>

It also needs SameBoy's own boot ROMs, `dmg_boot.bin` and for Color games
`cgb_boot.bin`: `make bootroms` in SameBoy, or from one of its releases. The boot
ROM decides which console it is.

## Using it

    python rebuild.py game.asm game.gb rebuilt.gb C:/rgbds-win64
    play rebuilt.gb game.asm game.json dmg_boot.bin 20 1

The numbers are millions of instructions and a seed for the buttons. A last argument
is what the names of six pictures of the screen start with. They show how far the
game got.

| In the report | Meaning |
|---|---|
| right, wrong | lines whose claims held every time, or failed at least once |
| open | the listing leaves it open, or its symbols cannot be looked up any more |
| misled by a store ... | wrong because of a store that is listed `at anywhere` or `at about ...`; the listing assumes that those do not hit known cells |
| not compared | the listing shows this code as part of another routine than the one that ran |
| `WRONG`, `MISSING` | a claim that failed, and where the game left the listing, with the step this first happened at. The first 25 of each |
| lists called complete | computed jumps that the listing knows all targets of, in every copy of the code. None of the targets they really went to may be missing |
| `INCOMPLETE` | a target that is missing from such a list. All of them |
| `IMPOSSIBLE` | code that ran although the listing says `never runs`. At most 8, by address |
| `RETURN` | a return that went to an unexpected place. At most 8, by address |

If the listing tells several readings by one instruction apart (`@00:0150#2`), none of them
is compared: the player only knows the last one. The same goes for what is wrong on a
line that says `(other copies differ)`: another copy may have run.

`ALL=1` in the environment lists every `WRONG` and `MISSING`; `IMPOSSIBLE` and `RETURN` always
stop at 8. `JUMPS=1` lists every target that a computed jump really went to, how often, and
whether the listing has it. That includes a `ret` to an address that was pushed by hand, and
a `jp` or `call` whose bank is not known or whose operand is in RAM and computed.
`WATCH=bb:aaaa` lists who wrote what the instruction at that address reads. `ELSEWHERE=1`
lists the lines that ran as part of another routine than the one they are shown in, with
the routines that were running when this first happened.

Two reports that are not mistakes of the listing are known. If code that was reached
by a jump runs a second time inside itself, the player looks up the values of the
inner run (`pokemonblue` at `00:1B5A`). And in a game that switches between stacks,
returns to other tasks are listed as `RETURN`.
