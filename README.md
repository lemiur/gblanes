# gblanes

A static analyzer for Game Boy and Game Boy Color ROMs. It walks a game "lane by
lane" from the entry point without running it, tracks what every register and
memory cell holds as an abstract syntax tree (AST), and writes:

- `<game>.asm`: a disassembly of the code it found, with values, conditions,
  loops, callers and jump targets as comments;
- `<game>.json`: lanes, routines, scopes, loops, indirect jumps, symbols and
  pointers.

How the tool developed, what each step brought, and what does not work yet is explained
in the [timeline](https://lemiur.github.io/gblanes/).

## Use

There are two versions: the current one in C++20 (`cpp`) and the original in Rust
(`src`). This file describes the C++ version; [cpp/README.md](cpp/README.md) says
what the Rust version does differently. The C++ version needs CMake and Visual
Studio 2022 or newer, or another compiler with `std::format`.

    cmake -S cpp -B cpp/build
    cmake --build cpp/build --config Release
    cpp/build/Release/gblanes game.gb -o results

    cargo build --release
    target/release/gblanes game.gb -o results

`gblanes --help` lists the options. If the linker reports `LNK1104`, the path of
this folder is too long for it: set `CARGO_TARGET_DIR` to a short path.

The Rust version stops after 120 seconds unless told otherwise (`--time-limit`);
the C++ version runs until it is done. If the analysis was cut short, a line near the
top of the summary starts with `INCOMPLETE`, and anything in the results may still have
changed. The summary is printed and is at the top of the listing; in the JSON,
`incomplete` has the reason.

Most of the data is kept in a temporary file that is deleted at the end, not in
memory. `--scratch <dir>` puts it in another folder; a fast drive helps. `--memory
<GB>` limits how much of it stays in memory at a time.

`--export` also writes `game.sym`, the names of all routines and jump targets for a
debugger, and `game.graph.json` for other programs: the scopes, what their symbols
stand for, what every routine returns, and all ASTs as one graph in which each of them
occurs once.

`--witnesses <file>` follows computed jumps to where they were seen to go in play. Each
line has a jump and one of its targets, such as `00:0033 01:4000`. `recall` writes such
a file if `WITNESSES=<file>` is in the environment.

The JSON can reach tens of megabytes for large games. An AST longer than about 600
characters is cut off with `…`.

## Reading the disassembly

| Notation | Meaning |
|---|---|
| `[g_C0A0]`, `at g_C0A0` | the cell at `$C0A0`. It is a **global**: some instruction stores to it at an address that is always the same, whether that is in the instruction or in a register. See below |
| `[rLCDC]` | a hardware register, with its name in `hardware.inc` |
| `ld hl, g_C0A0` | the number is used as the address of that cell, as it is. One that is used in another way, or where that is not known, stays a number: `ld de, $FFE0` can also mean "go back by 32" |
| `B@00:015E = $01 \| $02` | `B` is a symbol there: paths meet with these ASTs |
| `[$C000] = $03 + $05 (= $08)` | the AST, and its value if that is known |
| `[HL_in] = $00, at $C000-$C0FF` | the addresses a pointer can have; `about` is an estimate, or depends on where a table seems to end, `anywhere` means that they are not known; `in steps of 8`: only every eighth of them |
| `(if 00:0A36 did not change it)` | what was read is only right if the store at `00:0A36`, whose address is not known or seems to run past the end of work RAM, missed this cell |
| `ld hl, <computed>` | code in RAM whose operand the program fills in; the AST says with what |
| `(not certain that this is what is here: …)` | something that is not known may have been stored over this instruction in RAM; it and what follows are a guess |
| `(code that is only a guess stores something else here: 01:59E2 …)` | the instruction in RAM is certain, unless that code really runs. What it would store is followed as a guess, if it is a number |
| `L_RAM_C000_v2` | code at `$C000` where other code can be as well. Each version has a part of its own in the listing |
| `one of 2 instructions that can be here: [$C000]_in = $C3` | in this version, that is what the cell held |
| `(if interrupt handlers restore B)` | the program waits here for a handler that restores `B` on one way out, but on another one that is a guess it does not |
| `[$C100-$C1FF]@00:015E` | a symbol for each of these cells |
| `A_in` | value when the routine was entered |
| `A_after@00:0165` | result of the call at that address |
| `[$FF85]_now@00:016A` | an interrupt handler or a pointer may have changed it before it was read there; for a call: a pointer may have changed it before that |
| `[rLY]@00:0150` | hardware register, read at that address; or `[$A000]@00:0150` and the like in a cartridge without RAM, where nothing answers |
| `[$A000]_open@00:0150` | what was read there in the upper four bits, which the RAM of an MBC2 does not have |
| `[rLY]@00:0150#2` | another reading by the same instruction, in a loop or call that was executed; the number only tells them apart, and the one without a number was the first |
| `[rLY]@00:0150'2` | the same in one copy of a routine that is walked inside its callers |
| `(other copies differ)` | the code has several such copies, and the line does not hold in all of them. One that is certain is shown before one that is only a guess |
| `B_irq@00:0150` | an interrupt handler that does not restore `B` may have run there |
| `B_now@00:0150` | a call returns there, but a return with another stack pointer leads there as well, like `longjmp` in C, and then `B` can hold something else; or a task switch returns there, and `B` is that of the other task |
| `[?:$D000]` | the cell at `$D000` in the RAM bank that is selected, where it is not known which one that is |
| `[$C000]_powerup` | RAM nobody has written yet; with an address that depends on the way there, like `[SP@00:0150]_powerup`, what was there before |
| `A_long@00:0150` | what that instruction left in `A`; the AST is too long to repeat it, but `--export` writes it out |
| `lo(A@00:0150 + $80)` | only the low byte, where the sum can be more than a byte and is used in a word |
| `stop $01` | the byte after `stop` is not zero |
| `if ... == $00` | condition of the lane that takes the jump |
| `02:4100` | proven target: follows from the values alone |
| `02:4100~` | likely: nothing limits the table index, but every slot is code; other values were nonsense, but the program stores this address whole; or only an earlier search found it, and the listing says so |
| `02:4100?` | a guess: some values were nonsense, the bank is not certain, or a loop counts the address up and nothing says how far |
| `02:4100!` | not found by the analysis, but seen in play (`--witnesses`) |
| `(assumes that new tasks start in bank $01)` | a `ret` that switches between tasks: nothing proves which bank is selected when a guessed task starts, so it is the one from where its address was stored |
| `(assumes that bank $02 is selected)` | the address or its table is known, but the bank is not, because it changes in calls before; so it is the only one that was selected before them, and the targets are guesses |

The names are defined at the top of the listing, sorted by address, in the syntax of RGBDS. Behind
each one are the first instructions that show that the cell is a global:

    DEF g_C0A0 EQU $C0A0     ; stored at 00:0154 00:01AE 00:0213 00:0240 and 3 more

If all of them are only reached through a guess, that is said there, too. A name stands for the
address, so it is the same in every bank: `[2:g_D000]`. What `push` and calls store does not
count. Cells that are only read, or only reached through changing addresses, such as those of a table,
keep their address, and so do ranges and sums: `[$C100-$C1FF]`, `[$C100 + B_in]`. In the JSON all
texts have addresses. `globals` and `hardware` list the names with all of these instructions and with
`cell`, the text that the JSON has for the cell where no bank is given. `global` marks the symbols and
pointers that are such a cell.

## How it works

1. A **lane** starts at `$0100`, and one more for each interrupt that could be
   enabled. A conditional jump starts a lane that takes it, with its condition.
2. A **scope** is a straight run of code from an entry point, jump target or merge
   point. Where a lane arrives at a known scope, that scope gets another parent.
   Registers and cells whose ASTs differ become symbols with a list of ASTs,
   whether or not anything reads them, and the code after them is walked again.
   Returning to its own path is a loop.
3. A **routine** is walked once, with its inputs as symbols. Each caller gets the
   results with its own values filled in. Routines that jump where the caller
   says are walked inside each caller instead.
4. When all lanes are done, the next **pass** evaluates the destination of every
   indirect jump and starts lanes there. This repeats until nothing is new.
5. Then every computed address is evaluated in the scope that uses it. What was
   found out about pointers can change what the code does, so this too repeats
   until nothing is new.

Decisions worth knowing:

- ASTs are kept as they were built and only evaluated when their value matters: as
  an address, in a condition, or to compare paths. Values are remembered. The stack
  pointer and the ROM and RAM banks are always evaluated.
- Loops whose values are all known are executed (up to `--run-cap` instructions),
  so that code copied to RAM can be followed. Loops that poll a hardware register
  are assumed to end, but not after any particular number of rounds: they are only
  passed by if another round would leave the same behind, and otherwise treated like
  any loop whose number of rounds is not known.
- What an unresolved jump leads to is missing. If a routine contains one, it can also return
  in a way that was not found. A jump table without a known limit for its index counts as solved here
  if all its slots hold code. The listing says so above it (`open_at` in the JSON), and what a
  call of it leaves in the registers and in the cells that it is known to change is not certain:
  it is written as `A_after@00:0165`. Other cells that it changes in a way that was not found are
  not known. Apart from that, values, addresses, `always` and
  `never` only hold for the code that was found: in `cpu_instrs`, which loads one test
  after another to the same place, two instructions are said to never run because the
  way there is missing. If that includes all ways out of a routine, code
  after a call of it is only known from other paths. The listing then says that no way
  back was found.
- `complete` in the JSON says that every value the address of a jump can have was found
  and is a target. A single proven target can be one of several if that is not set. If certain code
  makes a call and no way back from it could be followed, no list that depends on callers or on cells
  is `complete`, and the listing names such a call. What other unresolved jumps lead to is not
  counted there.
  `indirect_jumps` also has each `ret` that leads anywhere else than behind the call that it
  ends. Its `destination` is `null` if no jump had to be solved for that.
- Guessed code that is out of step with better code, so that instructions overlap,
  is rejected.
- Rules simplify the ASTs. What they miss is found by trying: an AST or a set of
  conditions with at most 16 unknown bits is worked out for every value these can
  have. So `A & $1F == $FF` is known to be false, and so is `A >= $20` where
  `A < $10` holds. Conditions with more unknown bits go to a small SAT solver. If that
  does not find a contradiction soon, they count as possible.
- Both sides of a branch are walked even if the condition is always true; the
  comment then says `always` or `never`. Code that would need conditions that cannot
  all hold is marked `never runs`, and what it does is left out where paths meet. If a
  guess leads there, it is only marked as `reached only through a guess`: it can be real
  code whose callers were not found.
- After a write through a pointer that can lead to several cells, each of them may
  have changed, also for the routines that are called next. That holds for up to
  8192 addresses, or 256 if they are an estimate. If there are more or none are known,
  what is known about cells it could hit stays as it is. The same goes for the copy of work
  RAM at `$E000` if the addresses go on into it from work RAM for more than a page: where a
  loop starts and how often it runs are counted apart, which adds up to too much. The listing
  says so at the top, and marks every read that depends on it. In most games one or two stores
  are behind nearly all of these marks. For the list of interrupts that can be enabled, only
  stores whose addresses are no estimate count, and none that could be anywhere from `$FF00` to
  `$FFFF`: no program stores the same on every register of the hardware.
- An address in two cells can also change by half: if one byte is stored through a pointer
  that can hit either of them, or two bytes one cell before or after it. While a loop clears
  such an address, half of it is left for a moment. If nothing else speaks against the values
  of a jump, it is assumed not to use that. If a pointer can hit
  either half, a jump does not always list what that gives. Then it says so, and its list is
  not `complete`.
- If a routine is called with interrupts off, its cells are taken to hold what the caller stored
  in them. A handler can have come in between, before interrupts were turned off. A jump that
  depends on such a cell says so, and its list is not `complete`. For other instructions that is
  not mentioned.
- An interrupt can come between the two stores of such an address, or between the two reads.
  If its handler reads or stores the address as well, halves can end up together that belong
  to different ones. That is possible, but usually a mistake: a program that is written with
  care turns interrupts off, or the handler first looks whether the address is ready, and the
  analysis does not know that. So these mixtures are no targets. A jump that could use one says
  so, and its list is not `complete`. The same goes for another task that gets its turn between
  the two halves. For addresses of data that is not mentioned. What is
  stored over again before anything can read it does not count at all.
- RAM that the program never writes adds nothing to what is known, also not the RAM of a
  cartridge with a battery. A jump that depends on such a cell can be called `complete`.
- What is behind one pointer may have changed after a write through another one,
  unless the two can never be equal: they are a fixed distance apart, or the
  addresses of both are known and have nothing in common.
- Each time an instruction reads the hardware it can get something else, also when the
  loop or call around it is executed.
- The screen can block a store to video memory, and many hardware registers do not give
  back what was written. So what is read back from there is never taken to be what was
  stored, also if the address is computed. Only a pointer that could be anywhere is
  assumed not to lead there, and one that can lead to RAM is assumed not to lead to ROM.
  Of the RAM of the cartridge it is assumed that it is switched on if a pointer or the stack is
  there. The top of the listing says so.
- The same goes for a stack: what is pushed in ROM is lost, and in the other places it can be.
  If the stack pointer is known at a call, a routine that would store something there is walked
  inside its caller, where it is known what becomes of it. Only a return address is taken to
  stay there, because the program could not go on otherwise, except in ROM: there `ret` goes to
  what the ROM holds. If the stack pointer is not known, the stack is assumed to be in RAM. The
  top of the listing says so, and it names calls and pushes for which that is known to be wrong
  but that were not walked like that, for example because only a guess leads there, or because
  the stack is somewhere else each time. A `ret` from such a stack says `the stack can be outside
  of RAM`.
- `$E000-$FDFF` is the RAM from `$C000` to `$DDFF` once more. The listing calls each cell by its
  first address, also if the program uses the second one. Only `at ...` has the address that the
  program computes.
- The RAM built into an MBC2 has 512 cells of four bits. They repeat all the way to `$BFFF`,
  and the listing calls each of them by its first address. The upper four bits are unknown
  every time a byte is read: nothing drives these lines. They are 1 in most cases, and SameBoy
  always gives 1, but nothing guarantees that. An address that is stored there is lost.
- If the number of rounds of a loop cannot be calculated, the loop is gone through
  with every number that its pointer and counters can have. That is exact, too. Only
  if it depends on something unknown how far a pointer goes, its addresses are an
  estimate: 20 rounds, and then the rest of the memory it is in.
- A pointer that is moved step by step is assumed to stay in the kind of memory it
  started in, unless a loop with a known number of rounds takes it further.
- Stores through pointers are assumed not to change a return address on the stack. The
  summary says how many could, going by the addresses they can have, and where they are.
- Interrupts are assumed to find the registers the program has while waiting.
- A jump to code that first loads a new stack pointer never comes back. So a soft reset is no
  part of the interrupt handler that starts it, also if the handler pushes the address and
  returns there. The same goes for a jump to where the program starts, whatever it does there
  before it loads the stack pointer.
- What a handler changes can have changed for as long as its interrupt is enabled, also if
  the program looks only after `di`. From then on it stays the same. Which interrupts are
  enabled is known if `IE` is. If not, they are those that the program enables anywhere. A
  value that it has saved and puts back there enables nothing that was not enabled before.
- Handlers are assumed to restore the registers. Those that do not are listed at the top,
  with the registers they lose. If one way out restores them and only code that is a guess
  loses them, that is listed too, also where the program waits, but the handler is taken to
  restore them. All this counts where the program waits for an interrupt: at
  `halt`, and in short loops that look at a cell that the handler changes.
- A cell in switched RAM belongs to a bank. A store to one bank changes no other. While the
  bank is not known, the cell is the one that is selected, and nothing is known about it
  any more once another bank is selected. That includes the clock of an MBC3, the two modes
  of an MBC1, and RAM that is switched off. Only the ROM area below `$4000`, which an MBC1
  with 1 MB or more can switch as well, is taken to be fixed.
- If a routine or a handler selects the first RAM bank again before it ends, only what it
  stored has changed.
- Hardware registers do not simply give back what was written. Unused bits are 1, some
  registers cannot be read, and the sound registers are cleared without power. What
  changes by itself is read as unknown: also `KEY1`, the color numbers in `BCPS` and
  `OCPS`, and all sound registers. Sprites too, because DMA fills them.
- A table of jump targets ends where its first target or other known code starts, or where a
  number is no address of code. If only some of its slots were seen and not where it starts,
  the entries in front of them count for this, too. The byte `$FF` fills unused space, but it is also `rst $38`.
  It counts as code if the program certainly calls that routine, and there are not two in a
  row. Code that runs into eight or more of them is taken for data if that routine is walked inside
  each caller. If what is at $38 runs into the interrupt handler at $40, there is no routine, and `$FF`
  is never code. A routine that takes its return address, like `rst $00` in many games, can have a table
  behind each call. Those bytes do not speak against the code before.
- If there are too many ways to an index to follow them all, the entries of a table between
  those that were found are read as well. For entries that also hold a bank, those that
  were found have to agree on where it is. If a jump can go anywhere into a row of three or
  more `jp` instructions, only these count, not what lies between them. Targets that were
  found in this way are `likely`, never proven.
- If only half of an address comes from a table and the other half can be anything, the table
  says nothing about the jump. When most of such addresses are nonsense, none is used.
- An address that certain code stores whole, as a number, in the two cells that a jump reads is no
  mix-up. If the search finds it as well, it is likely at least, whatever else is found there. If
  the bank can change, the same code has to store that, too.
- Code that resets the stack pointer and goes on somewhere else leaves its callers
  behind: that ends the lane, and where it goes is walked as a routine of its own.
- A routine that puts another address in the place of its return address goes there: behind
  the data that follows the call, to an entry of a table there, or to an address from two
  cells in RAM. Such a routine is walked inside each caller. If the address is not known, the
  listing says so.
- Pieces of code can share a `ret` and still return to different places. It is followed on each
  path that leads there.
- `returns to HL_in, which looks like a saved register` at the end of a lane means that a `ret`
  finds a register on the stack that was saved there. This is taken for a path that never
  runs. `returns to $4E00, not known as a return address` is less clear: either it is such a
  path, or the code there is missing.
- An interrupt that only guessed code enables is walked, but counts as a guess.
- Code in RAM is only certain if the way there stored it, or if nothing else is ever stored
  there. If it can be one of several instructions, all of them are followed (up to 16), or
  none if the way there is only a guess. If something is stored there that is not known, the
  most likely one is followed as a guess, and so is what comes after it, also behind a call.
  Long stretches of one number count as cleared memory, not as code. A jump in RAM to one of the
  first addresses in ROM, like `jp $0000`, can be a gap that is filled in later. It counts if no
  code that runs without this jump stores another address there. A store with an address
  of which a whole byte is unknown is taken to miss the code, and so is one whose possible
  addresses are partly in ROM. The listing says so at each instruction that relies on it.
  Where so many different instructions could be that it looks like a buffer for data, only
  the most likely one is followed, as a guess.
- Code in RAM that certain code has put there stays certain if only guessed code stores something
  else over it. Numbers from there are followed as guesses, but not in a branch inside of a routine,
  and what is not known is left out.
  This also holds for stores through pointers, copies and moved cells. The listing names the
  stores at the instruction, and so does `guessed_stores` in the JSON. If only guessed code ever
  stores there, all of it counts. One case is not told apart: an *address* that guessed code hands
  to a certain routine, which then stores there, counts like any other.
- Guessed code that stores half the address of a jump in RAM does not make its other
  targets less certain. What that half would make is left out, and the jump says so.
- What a routine `returns` is only listed if it can have an effect on the rest of the program: on
  a branch or a jump, on what is stored in hardware, video memory, sprites or RAM of the
  cartridge, or on where something is stored. If every caller loads another number into `A` right
  after the call, `A` is left out, and so is a value that is only used to work out others which
  are never used. How long something takes does not count as an effect. The summary says how much
  was left out, for cells only of those in work RAM and high RAM: what is stored elsewhere always
  has an effect. If something is not known that could read a register or cell, it stays in the
  list: code behind a jump with missing targets, a read at an address that is not known, or an
  interrupt handler that may run at that time. In many games one such place keeps nearly
  every cell in the list, because it could read any of them. Two things are taken for granted:
  such code, and a read through a pointer that can lead elsewhere as well, do not look at the
  registers that other routines have saved on the stack. And a stack does not grow into cells
  that the program uses for something else. The JSON leaves out the same in `results`, where flags are listed, too.
  Only these lists are shorter: the instructions still say everything that they leave behind.

## Checking it

    ctest --test-dir cpp/build -C Release
    cpp/build/Release/recall game.gb 20

The tests analyze the small programs in `tests/roms` (assembled with RGBDS) and
compare the results with their sources. `recall` plays a game in a small emulator
with random input for 20 million instructions and counts the ROM instructions
that ran but were not found. It lists at most 15 places where the game left the known
code. It also compares the values the analysis is certain of,
the addresses that pointers can have, and the targets of computed jumps, with those that
occurred; `WRONG=1` in the environment lists where they differ. `SCRAMBLE=3` checks instead that
what the lists of results leave out has no effect. The Rust version has fewer tests and a
simpler `recall`: `cargo test --release` and `cargo run --release --example recall`.

`recall` uses an emulator of its own. The stricter check is in
[cpp/tools/play](cpp/tools/play/README.md): it assembles a listing back into a ROM,
plays that in SameBoy, and holds every line that runs against what happens.

To see what a change does to many games, `cpp/tools/sweep.py` runs `recall` over a
folder of ROMs and compares two builds. It names every ROM that got worse, because a sum
over all of them can hide that. Keep commercial ROMs outside this folder.

## License

[CC0 1.0](LICENSE): do whatever you like with it. You can copy, change, share and sell it,
without asking and without naming anyone. There is no warranty.

Two things in here belong to others and are not covered: the lines of
[SameBoy](https://github.com/LIJI32/SameBoy) that `cpp/tools/play/sameboy.patch` quotes
(under SameBoy's own license), and the Nintendo logo in the headers of the test ROMs, without which
no Game Boy starts them.
