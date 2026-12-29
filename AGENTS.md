# Working on gblanes

[README.md](README.md) explains the notation of a listing, [cpp/README.md](cpp/README.md) the
design and why the rules are what they are: read its section on what you are about to change. If a
document and the code disagree, the code is right; correct the document. All commands are run from
the top folder of the repository.

## In short

- `cpp/` is the analyzer. The Rust version is the first one, kept as it was: do not change it.
- What a listing calls certain has to be true, and accuracy comes before speed.
- One change at a time. If it corrects an error, it comes with a small test ROM and a test that
  fails without it.
- Look at every ROM that got worse, never only at sums.
- Commercial ROMs and their listings must never get into the repository. Do not push unasked.

## What the program does

`gblanes` reads a Game Boy or Game Boy Color ROM without running it. It follows every path from
the entry point and the interrupt handlers, and tracks what each register and memory cell holds as
an abstract syntax tree (AST). It writes `<name>.asm`, a commented disassembly, and `<name>.json`
for other programs. `gblanes --help` lists all options.

    cpp/build/Release/gblanes tests/roms/tables.gb -o <output folder>

Some lines of `tables.asm`. The program has three jump tables: the index of the first is compared
with 3, that of the second is masked, and nothing limits the third.

    ldh a, [rDIV]              ; 00:0153  A = [rDIV]@00:0153
    cp $03                     ; 00:0155
    jr nc, L_00_015F           ; 00:0157  if [rDIV]@00:0153 >= $03
    ...
    jp hl                      ; 00:017B  to word[lo([rDIV]@00:0153 * 2) + $017C]@00:0178'1, in all 3 copies: 00:0190~ 00:0192~ 00:0194~ 00:0196 00:0199 00:019C 00:01A2 00:01A5

After the `;` come bank and address, then what the instruction leaves behind, when a branch is
taken, and where a jump leads. The routine with `jp hl` is walked once for each of its three
calls. The mark behind a target says how far it can be relied on:

| Mark | `Proof` | Meaning |
|---|---|---|
| `00:0196` | `Proven` | follows from the values alone |
| `00:0190~` | `Likely` | from a table whose slots all hold code, but nothing limits the index; one of several `jp` in a row; stored whole by certain code, though other values are nonsense; or only an earlier search found it |
| `00:017E?` | `Guess` | some of the computed values were nonsense, the bank is not certain, or a loop counts the address up and nothing says how far |
| `00:0300!` | `Witnessed` | not found by the analysis, only seen in play (`--witnesses`) |

The guess is from `halfpatch`: `= 00:017E? 00:0181?, (1 computed targets do not look like code)`.
In parentheses is the reason why targets are uncertain or missing.

`always`, `never` and `never runs` are certain, as far as the code was found. `at about` is an
estimate and `at anywhere` an unknown address. `(if 00:0161 did not change it)` names a store that
the line depends on. [README.md](README.md#reading-the-disassembly) has the rest. If the summary
at the top says `INCOMPLETE`, the analysis was cut off, and anything may be wrong. In the JSON,
`complete` says that every value the address of a jump can have was found and is a target.

## Map of the repository

| Path | State | Contents |
|---|---|---|
| `cpp/src` | active | the analyzer |
| `cpp/tests` | active | the tests; `check.hpp` is the framework |
| `cpp/examples/recall.cpp` | active | plays a ROM in a small emulator and compares |
| `cpp/tools` | active | `sweep.py`: many ROMs, two builds; `play`: a listing in SameBoy |
| `tests/roms` | active | small test programs: source, ROM and labels of each |
| `src`, `examples`, `tests/programs.rs`, `Cargo.*` | frozen | the Rust version |
| `docs/index.html` | only if asked | the public timeline page |
| `results/`, `out/`, `target/`, `cpp/build*` | ignored by git | output and builds |

The files in `cpp/src`:

| File | Responsible for |
|---|---|
| `main.cpp` | options, files, messages for errors |
| `rom` | header, bank controller, `Loc`, `Error` |
| `decode` | bytes to `Instr` and `Flow`, text in RGBDS syntax |
| `expr` | `Arena`: building, simplifying, evaluating and printing ASTs |
| `sat` | small SAT solver for conditions that are too large to try |
| `state` | `State`: registers and memory, what instructions do to them, RAM banks, which interrupts can arrive |
| `pmap` | `PMap`: snapshots of memory that share structure |
| `ranges.hpp` | `Ranges`: sets of 16-bit numbers |
| `disk` | arrays that continue in a temporary file |
| `analysis` | `Analyzer`: scopes, routines, calls, loops, interrupts, passes, rejecting false targets |
| `eval.cpp` | `Analyzer` again: jumps back along the paths, telling code from data, jump tables |
| `values` | `Values`: sets of values for the whole program, for pointers and hard jumps |
| `liveness` | `Liveness`: which results of routines have an effect. Runs once, at the end of `Report` |
| `output` | `Report`: listing, JSON, summary, exports, names of symbols |
| `globals.cpp` | `Report` again: which cells have a fixed address, and their names in the listing |
| `hash_map.hpp`, `flat_set.hpp`, `rc.hpp` | containers |

`CMakeLists.txt` lists the sources one by one, so a new `.cpp` has to be added there.

## How the analysis works

The comments at the top of `analysis.hpp`, `expr.hpp`, `state.hpp`, `eval.cpp` and `values.hpp`
are the best short introduction.

### Data

| Type | What it is |
|---|---|
| `Loc` | bank and address. Outside `$4000-$7FFF` the bank is 0 |
| `E` | number of an AST in the `Arena`. Equal trees have the same number, and a tree never changes |
| `Key` | names a register, a RAM cell (`mem_key`), or the cell at a computed address (`SYM \| tree`) |
| `State` | registers `r`, memory `mem`, and `blurred`: cells that a store through a pointer may have changed since |
| `Scope` | a straight run of code: state and conditions at its start, symbols (`phi_regs`, `phi_cells`), `parents`, edges out (`succ`), how it ends |
| `Edge` | a way from one scope to another, with state and conditions; `dead` if it can never be taken |
| `Func` | a routine: scopes, callers, and `summary`, the state when it returns. `inlined`: walked inside each caller |
| `Site` | a call, with the state it hands over |
| `Jump` | a computed jump, call or return: address, bank, conditions, targets with their `Proof` |
| `Pointer`, `Leads` | where a computed address can lead, in one scope and anywhere |

A value that is not known is a symbol. Its `Op` says where it comes from: `In` (`A_in`), `Phi`
(paths meet, `A@loc`), `Out` (a call, `A_after@loc`), `Vol` (a handler or pointer may have changed
it, `_now@`, `_irq@`), `Hw` (hardware; `_open@` for bits that the RAM of an MBC2 does not have),
`Load` (read through an address), `Init` (`_powerup`), `Long` (short for a tree that is too long to
repeat, `_long@`).

### Order of a run

`Analyzer::run_passes` repeats these steps:

1. `rank_routines`, then `settle`: takes scopes from the queue, called routines first. `process`
   merges what the parents of a scope say (`merge_parents`) and walks it (`walk`) if that is new.
   When a routine has nothing left to do, `accelerate` executes its loops if all values are known,
   and `publish` tells the callers what is new.
2. `sweep` forgets scopes that nothing leads to any more.
3. `find_certain`, `add_interrupts`, `find_wram_bank`, `find_certain` again,
   `inline_stack_tricks`, `follow_stacks_off_ram`, `find_routine_at_38`, `learn_calls`,
   `look_again_at_returns`, `find_tail_calls`, `find_shared_returns`, `rescan`, `watch_tasks`.
4. `collect_ram_code` and `settle_ram_code`: which bytes are stored where code in RAM could be.
5. `reject_bad_targets` takes out targets that lead into nonsense.
6. `resolve_jumps` works out the computed jumps, and which instructions can be in RAM
   (`JumpKind::Code`). `find_unsure_returns` says where that leaves the callers.
7. `simplify` turns symbols that only stand for one value back into it, followed by `settle`,
   until there are none left.
8. Only if nothing has changed so far: `resolve_jumps` for the jumps that were left to rest, then
   `follow_pointers`, which looks up every computed address, stacks at a symbol, the hard jumps and
   what else is stored in `IE` (`find_enabled`) in `Values`. If that changes nothing either, `review_targets` judges the marks of all targets
   anew. After that, rejected targets get another chance, twice at most.

It ends after a pass that changed nothing and left the queue empty, or as `INCOMPLETE` if a limit
is reached or the drive is nearly full. A step makes it go on by calling `enqueue` (merge the
parents again) or `rewalk` (walk the scope again in any case) and by returning `true`. Every step
that can take something back has a bound, such as `Jump::revised`, `Scope::unstuck` or `Func::withdrawn`. A new one
needs that as well, or two rules can undo each other forever. See
[How the analysis comes to an end](cpp/README.md#how-the-analysis-comes-to-an-end).

### Walking

- `walk` goes through a scope with `step`. `State::exec` does what an instruction does;
  `State::load` and `State::store` decide what a memory access gives and what it may have
  overwritten. Jumps, calls and returns go through `jump`, `call`, `ret` and `transfer` to `edge`.
- `judge` decides what the address is that a `ret` has popped, in a fixed order, and `arrive` acts
  on it. If paths with different return addresses share the `ret`, `popped_words` goes back to
  where they met, and `judge` decides for each. A return that is missed is not only missing code:
  the loop around the call is not seen, and what was true in the first round looks certain. See
  [Where a `ret` goes](cpp/README.md#where-a-ret-goes).
- Code that first loads a new stack pointer starts the program over (`sets_stack`,
  `start_over`), and so does a jump to `program_start`. It is no part of the routine or handler
  that goes there. A `ret` in the start of the program finds no address left by a caller
  (`is_start`).
- `under` adds the condition of a branch. If it contradicts the others, the edge is dead: the code
  is walked, but does not count where paths meet.
- `merge` puts states together. What differs becomes a `Phi`. Only conditions that all parents
  share are kept.
- `enter` calls a routine. It is walked inside the caller if it is `inlined` (`set_inline`: it
  jumps where its caller says, or uses its return address) or if the caller's stack is not in RAM
  (`stack_matters`), executed if it has a loop and all it needs is known (`run_call`), and
  otherwise its summary is filled in with the caller's values (`apply_one`).
- `run_from` executes loops and calls while every branch is decided, up to `--run-cap`
  instructions. That is how copied code becomes known.

### Where values are worked out

| Way | Function | Used for |
|---|---|---|
| one tree by itself | `Arena::eval`: rules in `simplify`, then every value of up to 16 unknown bits in `settle` | addresses, comparing paths |
| conditions together | `Arena::possible`; `solvable` with the SAT solver | contradictions |
| back along the paths | `Analyzer::solve`, one step in `expand` | jumps. Values that belong together stay together, but the steps are limited |
| sets for the whole program | `Values::reach`, `Values::solve`; loops in `around_loop`, `through_loop` | every pointer, and jumps that `solve` could not finish |

Instructions build lazy trees with `Arena::make`; `mk`, `bin` and `un` make evaluated ones.
Functions that look at the structure of a tree expect an evaluated one, so call `eval` first.

### How a jump gets its targets

1. `indirect` notes the jump when it is walked. A constant address is a target at once. A new copy
   of a jump starts with what another one has (`copy_targets`).
2. `resolve_jumps` calls `solve_target`. That tries the values which the checks of an index let
   through (`limited_values`), then goes back along the paths (`solve`), and if that fails once
   more with every check counted (`by_checks`). If there are still too many ways, but the program
   masks the index, the few values that are left are tried wherever it comes from (`by_masks`).
3. `find_targets` turns values into targets. `plausible` asks whether there can be code
   (`starts_well`, `leads_nowhere_bad`; `behind_call` says what stands behind a call). `table_end` and `wide_table_end` say where a table ends,
   `fill_gaps` reads entries between those that were found, `row_of_jumps` recognizes rows of
   `jp`, and `given_targets` takes what callers hand over as plain numbers. `drop_half_cleared`
   takes out what is left of an address while a loop clears it.
4. If values are missing, `follow_pointers` asks `Values::solve`, and `finish` for the ways that
   were left over. If that gives all values and each is code, it replaces what was found so far
   (`by_sets`). `add_witnessed` adds what was seen in play.
5. `reject_bad_targets` takes out what runs into an illegal opcode or is out of step with better
   code (`out_of_step`).
6. `review_targets` makes what the last searches no longer say (`Jump::latest`) likely at most, or
   takes it out if they rule it out.
7. `weigh_targets` leaves out what points into an instruction of code with less doubt, and takes it
   back if that changes. For `review_targets` the searches still say these targets.

### How certainty is decided

- **Targets.** `find_targets` starts with `Proven`. If some values are nonsense or the index is
  not limited, targets from a table are `Likely`, and others a `Guess`. So is the same address in
  several banks. What `given_targets` finds is `Proven` all the same, and what `stored_whole`
  finds is `Likely` at least. If values are only missing, the marks stay, but the list is not
  `complete`. Only what a loop counts up before the jump is a `Guess` then, because the jump
  sees its last round and no other (`Solved::rounds`). `Jump::problem` has the text in
  parentheses, and `Joined` in `output.cpp` adds how many targets the last searches did not
  find.
- **Code.** `find_certain` follows the program without guesses; `~` targets are taken. `doubts`
  counts the guesses, then the likely targets, on the best way to each scope. If two pieces of
  code contradict each other, the one with more doubt goes. `Scope::dead` says that all ways to
  a scope contradict themselves. Only if no guess leads there, `find_never_run` calls that
  `never runs`.
- **Values.** A value is certain if no symbol is left in it. So whatever may have changed a cell
  has to turn it into a symbol: interrupts (`State::arriving`, `after_interrupts`), stores through
  pointers (`blurred`, `may_be_hit`, `may_meet`), another RAM bank (`switch_bank`). A store that
  can lead to too many cells (`Ranges::few`) does not do that. The listing names it, and the reads
  that depend on it (`Report::find_assumptions`).

### Where to look

| Symptom | Start at |
|---|---|
| `too many combinations to try them all` | `solve`, `expand`, `rank` |
| `nothing limits the table index` | the condition got lost: `merge`, `under`, or `rows_of_checks` does not see it |
| `N computed targets do not look like code` | `plausible` and what it calls; is the bank right? For a cleared address `drop_half_cleared` |
| a table is too long or too short | `table_end`, `wide_table_end`, `code_starts` |
| `a loop counts it up` | `counted_by`, `Solved::rounds`. Where a simple text ends is found by `scan` and `run_past` |
| `depends on …` | the symbol that is named: where does it get its value? |
| `only a guess in the last search` | what an earlier search knew that the last one does not; `Jump::latest`, `review_targets` |
| `only found by an earlier search` | why the last one gave up: the reason in front of it, `solve`, `Jump::latest` |
| code was found and is gone again | `rejected`, `out_of_step`, `doubts` |
| wrong register or cell | `merge_register`, `agree`, `apply_one`, `State::load`, `State::store` |
| a loop is given up although the pointer starts at a few known addresses | one bad start is enough: `table_of`, `lost` in `every_round` |
| wrong or estimated address | `find_pointers`, `Values::reach`, `around_loop`, `through_loop`; if a loop kept its first value, `Values::waited` |
| unknown addresses in a large game | `MAX_WORK` and `MANY_SETS` in `values.cpp`. The summary says if one was reached |
| a list is called complete and is not | the end of `find_targets`, `keep_stored_together`; if callers are missing, `find_cut_calls`; for an address in two cells `words`, `find_mixed` and `both_halves` |
| code in RAM is missing or `not certain` | `collect_ram_code`: is `more` set, and by which store? Then `opcode`, `find_versions` |
| `code that is only a guess stores something else here`, or it should say so | `find_real`: how is that code reached? Then `stored_code`, `not_counted` |
| a `ret` leads nowhere, or somewhere wrong | `judge` first; `popped_words` if paths share it |
| pass after pass walks the same scopes, and nothing is new | a check after the pass that sees something else than the walk, as `find_shared_returns` once did |
| an interrupt is taken for enabled that never is, or the other way round | `add_interrupts`, `find_enabled`, `Ranges::can_enable`, `withdraw_handlers` |
| `never` or `never runs`, but it happens | `under`, `Arena::possible`; is it the same reading, copy or round? Is a way there missing? |
| what a call leaves is wrong, or it is `_after` and should be known | `open_end`: which ends of a routine count as not known. Then `doubt_results` |
| a result is not listed although something uses it, or the other way around | `Liveness`: `read` for what an instruction uses and which code is not known, `find_ways` for what comes after it |

## Build and test

You need CMake 3.20 and Visual Studio 2022 or newer, or another C++20 compiler with `std::format`;
GCC 15 and Clang 21 were used. There are no dependencies. Without Python 3, CMake leaves out the
`sweep` test. Visual Studio, with the programs in `cpp/build/Release`:

    cmake -S cpp -B cpp/build
    cmake --build cpp/build --config Release --parallel 3
    ctest --test-dir cpp/build -C Release --output-on-failure --parallel 3

GCC or Clang, with the programs in the build folder itself:

    cmake -S cpp -B cpp/build-gcc && cmake --build cpp/build-gcc --parallel 3
    ctest --test-dir cpp/build-gcc --output-on-failure --parallel 3

- Release is the default. A full build takes about 1.5 minutes with three threads.
- MSVC gives no warnings with `/W4`. Keep it that way. GCC and Clang get `-Wall -Wextra`.
  GCC 15 gives 17 older ones: missing initializers, and `free-nonheap-object` in `Values::atoms`.
- `-DGBLANES_ASAN=ON` builds with AddressSanitizer, in a folder of its own. With MSVC the tests
  hang silently if the folder of `cl.exe` is not in `PATH`.

| Suite | Covers | Takes about |
|---|---|---|
| `units` | ASTs against plain arithmetic, trying every value, the SAT solver, `Ranges`, `PMap`, `DiskArray`, `State`, `Wiring`, hash map and its order | 8 s |
| `programs` | the whole analysis of the ROMs in `tests/roms`, compared with what their sources say must happen | 30 s |
| `sweep` | that `sweep.py compare` names what got worse or was cut off | 1 s |

One suite, or single tests by name:

    ctest --test-dir cpp/build -C Release -R programs --output-on-failure
    cpp/build/Release/programs banks_are_tracked stack_tricks_are_followed

## Checks beyond the tests

| Question | Check | What it cannot show |
|---|---|---|
| Is code missing that really runs? Are registers, addresses and complete lists right? | `recall` | what random buttons never reach; memory cells, conditions, text. Its emulator is simple and can be wrong |
| Did a change make any game worse? | `sweep.py` | why, and which of two claims is right |
| Does each line of a listing hold? | `play` | code that never ran, lines with `(other copies differ)` or several readings (`#2`) |
| Do the instructions give the bytes of the ROM? | `rebuild.py` | whether those bytes really are code |

They can show that a listing is wrong, but not prove it.

### recall

    cpp/build/Release/recall game.gb [million instructions, default 40] [time limit in seconds]

It plays the ROM with random buttons, always the same ones, then analyzes it and compares. The
exit code is 0 even if something is wrong.

| Line | Meaning |
|---|---|
| `executed`, `found`, `missed` | instructions that ran, and how many of them are in the listing or not. `executed` does not depend on the analysis |
| `thought impossible` | ran, although the listing says `never runs` |
| `analysis found N (M without guessing)` | instructions in the listing, and those reached without a `?` target |
| `overlap` | instructions that start inside another one. At most one of the two is real |
| `EMULATION CRASHED` | at an illegal opcode. It may be the emulator's fault |
| `missed X reached from Y` | where execution left the known code: at most 15 places, sorted by address, not by time |
| `registers: K of T known, W of those wrong` | seven registers at each instruction in ROM that ran. `known`: all values are numbers |
| `pointers: U used, R right …, W wrong, X unknown` | instructions that use BC, DE or HL as an address. `right` includes estimates |
| `computed jumps: … W of those wrong; N others miss a target` | `wrong`: the list was called complete, but the jump went somewhere else |
| `values: N stores through pointers were given up on` | only if `MAX_WORK`, `MAX_SETS` or the time limit was reached: more addresses are unknown than would have to be |
| `values: N cells and stacks …` | more than `MANY_SETS` sets: these count less exactly |

What is `wrong` or `impossible` is a false claim, unless it comes from a store `at anywhere` or
`at about` that the listing names, from code that is missing, or from the emulator.

Environment variables. The first two count as soon as they exist, even as `WRONG=0`:

| Variable | Effect |
|---|---|
| `WRONG=1` | examples of wrong registers and addresses, and of jumps with missing targets |
| `OPEN=1` | the instructions whose address is unknown, and why |
| `TRACE=bb:aaaa` | does not analyze: prints up to 60 instructions before this place ran for the first time |
| `WITNESSES=<file>` | writes where computed jumps went, for `gblanes --witnesses <file>` |
| `LISTING=<folder>` | also writes the `.asm` and `.json` of `gblanes`. The folder has to exist |
| `SCRAMBLE=<n>` | compares nothing else: plays `n` times and overwrites what the lists of results leave out. `DIFFERENT` means that one of them does have an effect, or that code is missing |

### sweep.py

    python cpp/tools/sweep.py run <recall> <folder with ROMs> <output> [options]
    python cpp/tools/sweep.py compare <output of the old build> <output of the new one> --gate

`<recall>` is the program, on Windows with `.exe`. `run` writes what it says about each ROM to
`<output>/<ROM>.txt`. It can be stopped and started again: what is finished is skipped. The
numbers are the defaults:

| Option | Meaning |
|---|---|
| `--million 5` | instructions to play |
| `--jobs 8` | ROMs at the same time. Lower it on a shared computer |
| `--timeout 600` | seconds until an analysis is cut off. A later run with a longer limit tries it again |
| `--sample N` | only N ROMs, always the same ones as long as the folder does not change |
| `--only a b` | only ROMs with one of these texts in their name; with `--sample`, only those in it |
| `--listings`, `--scratch <folder>` | also write the listings there; put temporary files there |

Every build needs an output folder of its own: `build.json` in it holds the hash of `recall` and
the number of instructions, and a run with others stops.

`compare` adds up what both builds finished, then names every ROM to look at: more `missed`,
`impossible`, wrong registers or wrong pointers; more than 1.3 times the code; or finished before
and not any more. With `--gate` it exits with 1 if there is one, or if no ROM was finished by
both. What was cut off is not added up, because that depends on the speed of the computer.

Fewer known registers, more unknown pointers or less certain code are only in the table; the gate
does not look at them. For the line on computed jumps, which `compare` does not read:

    grep "computed jumps" <output>/*.txt | grep -v ", 0 of those wrong"

### play

[cpp/tools/play/README.md](cpp/tools/play/README.md) says how to build it. It needs GCC (on
Windows in WSL), SameBoy with a patch, its boot ROMs, and RGBDS.

    python cpp/tools/play/rebuild.py game.asm game.gb rebuilt.gb <folder with rgbasm and rgblink>
    play rebuilt.gb game.asm game.json dmg_boot.bin 20 1

`rebuild.py` has to say `0 differ` and `identical to the cartridge`, and exits with 1 otherwise.
It also writes `rebuilt.gb.ram`, which `play` needs. The numbers for `play` are millions of
instructions and the seed for the buttons. Use two seeds, and `cgb_boot.bin` for a listing that
says `analysed as Color`.

Look at `WRONG`, `MISSING` and `IMPOSSIBLE`. The first two are sorted by time, and the first one
often causes others. `ALL=1` lists all of these two, `WATCH=bb:aaaa` who wrote what an instruction
reads. The exit code is 0 even if something is wrong. The readme explains the rest.

## Changing the analyzer

1. Work on a branch in a [worktree of its own](#working-next-to-other-agents). Build the state you
   start from and keep a copy of its programs: without them there is nothing to compare with.
2. Find the cause. For missing code, take the first jump that leads there: see `missed` in
   `recall` and what `TRACE` shows, or `MISSING` in `play`. [Where to look](#where-to-look) names
   the functions for the reason in parentheses. `WITNESSES` and `--witnesses` show how much would
   follow if this jump were known. For a wrong claim, go back from the first wrong line to where
   the listing and the machine part.
3. Write the smallest program that shows it, and its test. See the test fail.
4. Correct the cause. A rule has to follow from what the hardware or the program does, and its
   comment says from what. Do not add one that only fits one game. Look for code that decides the
   same thing elsewhere: the walk along the paths and the sets in `values` have to agree.
5. One change at a time, and measure each by itself.
6. Check in this order, and go on only if the step before is fine:
   - `ctest`, in seconds;
   - the games the change can affect, with `sweep.py run --only`, in minutes;
   - the sample, with `sweep.py run --sample 120`, in hours;
   - before results are published: the 17 games of `results/`, and their listings played in
     SameBoy with two seeds. That folder is not in the repository. If you do not have it, say in
     your report that this step is missing.
7. Give every build its own output folder, and start long runs from a copy of the programs, so
   that the next build does not get in the way. Do not analyze a game twice: use `--listings`.
8. `sweep.py compare --gate` has to pass against the last accepted build, or every ROM it names
   has to be explained in the commit message.
9. Correct the documents, too.

If a change is not meant to change results, the listings of both builds have to be the same byte
for byte.

### Making a test ROM

Write `tests/roms/<name>.asm`. Start with a comment that says what it shows, then
`INCLUDE "head.inc"`. For a cartridge with RAM see `rambanks.asm`, for a Color header and an
interrupt handler `workbank.asm`. The code starts at `Start`, ends in a loop, and has a label for
everything the test looks up. In `tests/roms`, with [RGBDS](https://rgbds.gbdev.io):

    rgbasm -o <name>.o <name>.asm
    rgblink -n <name>.sym -o <name>.gb <name>.o
    rgbfix -v -p 0 <name>.gb

Delete the `.o`. The newer ROMs come out byte for byte like this with RGBDS 0.9.3; older ones had
other options, so do not rebuild them without a reason.

These belong to one ROM:

- `<name>.asm`, `<name>.gb` and `<name>.sym`. It is `.gb` for the Color too: git ignores `.gbc`;
- a test in `cpp/tests/programs.cpp`, and its `TEST(...)` in the list in `main`;
- the name in the list in `json_is_well_formed`;
- if the Rust version makes the mistake too, a mention under "Differences from the Rust version"
  in `cpp/README.md`.

Tests call `analyze(name, options)` and look at the result with `has` (text in the listing),
`json_has`, `only_reached(yes, no)` (labels whose code was found or not) and `line_at`. They see
the listing with addresses, as if no cell had a name: `[$C0A0]`, `[LCDC]`. `has_named` looks at what
is really written.
`branches(r, open, closed)` is for values: the program compares and branches with `jr`. The branch
right before each label in `open` can go both ways; the one at each label in `closed`, plus an
offset in bytes, is `never` taken. Test both, so that a correction does not simply make everything
unknown.

### A gain or only a shift

- Never go by the sums: one game lost 70% of its code while the sum stayed the same.
- A gain is fewer `missed` with the same `wrong` and `impossible`. More code without fewer
  `missed` is mostly data that was taken for code. Fewer `known` registers can be right:
  something was claimed before without a reason.
- A loss is not always a reason to go back. A better solver can lose what a worse one had found
  by luck. Look at the first jump that leads to missed code, and correct that.
- If `executed` differs, `recall` itself has changed. Build the old analyzer with the new
  `recall.cpp` and compare again.

### What has to change together

| If this changes | look at |
|---|---|
| the text of a listing | the header in `Report::disassembly`, the table in `README.md`, the parser in `play.cpp`, the patterns in `rebuild.py`, the tests |
| how a text shows a cell or a single address | `Report::with_names` in `globals.cpp`: it looks for `[$C0A0]`, `[LCDC]` and `at $C0A0` in the finished text |
| the text of `recall` | `COUNTS` in `sweep.py`, `report` in `sweep_test.py` |
| what `walk` does with a state | `Report::replay`, and `claims` in `recall.cpp`: both go through finished scopes again |
| registers at the start | `State::at_reset`, and the constructor of `Cpu` in `recall.cpp` |
| what an instruction does in `State::exec` | `wire` in `liveness.cpp`. A test compares them |

### Commits

Commit your work only if you were asked to. The title says in plain words what is different now,
the text why. First look through `git status` and the difference for listings, ROMs and private
details.

## Coding style

There is no formatter. Go by the code around yours.

- **Names.** Types `LikeThis`, functions and variables `like_this`, constants `LIKE_THIS`. Whole
  words that read like what they answer: `starts_well`, `loses`. Short ones only for what is
  everywhere: `ar`, `sc`, `f`, `st`. Tests are sentences: `banks_are_tracked`.
- **Comments.** `///` before a declaration says what it is or returns, `//` inside a function why
  something is done. Whole sentences in simple English, at most 95 characters wide. They give the
  reason in the hardware or in how programs are written, without names of games. Each header
  starts with what it is for.
- **Constants.** A limit is a `constexpr` with a comment that says what it limits, at the top of
  the file or in the only function that uses it. The code still has some plain numbers.
- **Not known** is `std::nullopt`, an empty result or a symbol, and the comment says so: "Nothing
  if …".
- **Errors.** What the user can do something about is `throw Error{text}`, and `main` prints it.
  `std::logic_error` is for mistakes in the program. In `cpp/src`, only `main.cpp` prints.
- **Form.** Four spaces, lines up to about 120 characters. Early `return` and `continue`. No
  braces around a single short statement. `const` wherever possible. `static_cast` for conversions
  that lose bits. Own header first, then those of the project, then the standard library, sorted.
- **Order.** Results must not depend on the compiler. Never build two trees in one argument list;
  use a variable for each. Never walk through a `std::unordered_map`; `FxMap` and `FxSet` have a
  fixed order. See [Keeping the output stable](cpp/README.md#keeping-the-output-stable).
- Only the standard library, and only one thread. Documents use the same plain language.

## Pitfalls

- `gblanes` writes `<name>.asm` into the current folder, or the one after `-o`, without asking. In
  `tests/roms` that overwrites the source of the test ROM, and `--export` its `.sym`.
- `.gitignore` stops ROMs, but listings only in `results/` and `out/`. An `.asm`, `.json` or
  `.ram` anywhere else can be committed by mistake.
- Git keeps every file as it is, and the tests compare bytes. Some files have CRLF, such as the
  `.sym` files. Do not convert line ends.
- `0` as the time limit of `recall` or `sweep.py` stops the analysis at once. Only for `gblanes`
  does it mean "no limit".
- Large games write several GB of temporary files. With less than 5 GB left on that drive the
  analysis stops as `INCOMPLETE`. `gblanes` and `sweep.py` have `--scratch`; `recall` and the
  tests use the folder in `TMP` and `TEMP`, or `TMPDIR` on Linux.
- `--listings` writes nothing for ROMs that are finished in the output folder. Two ROMs that only
  differ in `.gb` and `.gbc` write the same listing.
- Many test ROMs can jump anywhere, such as `tables` and `doubts`. In `recall` they
  run into nonsense, and that says nothing. `merge`, `bounds`, `far` and `oldbank` do not.
- If a wrong value in `recall` makes no sense, check it in SameBoy first.
- A symbol means the last time that something happened. In this round of a loop and in the one
  before, it has the same name and another value: see
  [Going back in time](cpp/README.md#going-back-in-time).
- MSVC 14.50 compiled one statement wrong. If something looks impossible, compare with another
  compiler: all of them have to write the same files.

## Settled

Do not reopen these. The owner has decided them.

- Accuracy comes before speed, and no analysis has to be done within two minutes. `gblanes` has no
  time limit by default, and precision is not traded for speed. Only test runs over many games
  are cut off.
- What a listing calls certain has to be true. If it is not known, the listing says so.
- Every cell that qualifies gets a symbol, even if nothing reads it. Large data is kept in
  temporary files.
- `~` targets (likely) count as code that needs no guess.
- Commercial ROMs may be used for testing, but they must never get into git. Use a folder with
  ROMs outside the repository.

## Tried and measured

From 26 to 28 December 2026, with up to 14 small and 13 larger games. None of these is in the program. Do not
try them again without a new idea. Add what you measure yourself.

| Idea | Result |
|---|---|
| Do not count what `~` targets lead to as certain | 504 fewer missed instructions, all in one game, where keeping all conditions of a path (`MAX_CONDS`) gives the same gain without harm. A quarter less time for the larger games. But 21 and 26 false registers in `Mercenary Force` and `Othello`, which had none, and 8 instructions that ran are called impossible |
| Take `~` targets for guesses | the same gain and the same kind of false claims, and the listing of `The Addams Family` grows to 3.5 times its size |
| Never clear `rejected` in `set_inline` | no better anywhere, and a game that took 8 seconds did not finish in 5 minutes |
| Take out targets that only an earlier search found, if the last one was complete but did not take the value for a target | 70 targets fewer in 8 games, none of them was taken in play; but it can lose real code (`lookups`) |
| Give such jumps a last search with all 1500 steps, not 300 | helps a quarter of them at most. `World Cup Striker` was not finished after 30 minutes instead of 4 |
| Keep 256 MB per table in memory instead of 8 | same results, same time: the system needs about 3% of the time, also in games that run for an hour |
| Walk the routine around a table jump for each caller, too | `Mazekko Monster` gets back its last missed instruction and `NHL Hockey '95` 4,574 certain ones, but `Monster Max` gets 37 wrong addresses and takes twice as long |
| Let `scan` follow a counter in a register | `Nikkan Berutomo Club` gets 9,130 certain instructions instead of 2,978, but misses 120 and has 2 wrong registers. `Dr. Franken II` loses 2,303 certain ones |
| Take it for granted that a pointer does not read what its own routine has pushed (`Liveness`) | 1,124 instead of 939 of 1,179 registers left out in `Tetris`. Routines do read their own stack, so nothing speaks for it |
| Follow loops that count the low byte of an address on every page | `Sa-Ga 2` loses 5,027 certain instructions: indexes without a limit look like something that is known |

## When to stop

This section is a proposal that the owner has not confirmed. Take it as the default. What the
owner says goes first.

A round of work is finished when the tests pass, the gate names nothing unexplained, and SameBoy
finds no new `WRONG` or `IMPOSSIBLE`. Then report and stop; do not start on the next game unasked.

Stop and ask if two changes in a row find less than 0.2% more of the executed code, or if the
next step would be a rule for a single game. These are known limits, not work to pick up without
being asked: games with their own script language, and different code that is loaded to the same
place in RAM.

## Working next to other agents

- Others and long runs may be using the main checkout. Take a worktree of your own:
  `git worktree add <folder> -b <branch>`.
- Only one agent at a time changes `cpp/src`. If somebody else does, say what you need.
- Files that you did not change can be somebody's unfinished work. Do not restore, format or
  commit them.
- No bare `git stash` or `git stash pop`: all worktrees share one stash, and you could take
  somebody else's changes. To put work aside, make a temporary commit on your own branch.
- Build into your own folder, such as `cpp/build/<task>`, and leave those of others alone.
- Stop only processes that you started, by their number and not by their name. Do not shut down
  WSL; other work may be running in it.

## Never

- Commit commercial ROMs, their listings, or anything else that is made from them, such as
  rebuilt ROMs and pictures. `.gitignore` only lets ROMs in `tests/roms` through; keep it so.
- Put private paths, names or addresses into the repository. It is public, and what was public
  once cannot be taken back.
- Push, or change the timeline page, without being asked.
