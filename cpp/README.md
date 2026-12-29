# gblanes in C++

A rewrite of the analyzer in C++20, without dependencies. What the program does,
and how to read its output, is described in the [main README](../README.md).

## Build

    cmake -S . -B build
    cmake --build build --config Release
    ctest --test-dir build -C Release --output-on-failure

This makes `gblanes`, `recall` and the tests; with Visual Studio they are in
`build/Release`. `-DGBLANES_ASAN=ON` builds with AddressSanitizer.

It was built with MSVC 14.44 and 14.50, GCC 15 and Clang 21; all of them write the
same files. MSVC 14.50 compiled one statement wrong when it optimized the whole
program, `std::string(70, '=')`; the last four characters were zero. It is avoided in
`Report::scope_header`, and a test looks for such characters.

## Differences from the Rust version

Until 23 December 2026 both versions wrote the same files, byte for byte. Since
then this one has gone its own way. The Rust version

- gives a cell a symbol only if some instruction reads it;
- lists everything that a routine leaves behind as its result, also if nothing uses it;
- stores the value of an AST as soon as it is made of constants only;
- only lists writes through unknown pointers (`unresolved_writes` in the JSON), and
  does not work out where they lead;
- does not say where a `ret` leads that goes anywhere else than behind the call that it ends;
- keeps everything in memory, more than 20 GB for some games;
- stops after 120 seconds by default and after 60 passes, here there is no time
  limit and the limit is 1000 passes (`--time-limit`, `--max-passes`);
- only simplifies by rules, and only notices that conditions contradict each other
  if one is the exact opposite of another;
- estimates where a pointer goes in every loop that does not simply count: with
  another loop inside, several tests, or uneven steps;
- takes a target that a caller hands over as a plain number for a guess, if other
  callers of the same jump are unclear;
- doubts the targets of a jump in RAM if code that is only a guess stores half of its
  address, and lets any such store change what code is there;
- takes code in RAM for certain although the program changes it: an operand that is filled in
  later keeps the number that was there first, unless it is that of a `jp`, and where one of
  several pieces of code is copied, none is followed (`operands`, `versions`, `rehook`,
  `overlaid`, `overwritten`, `builtup`, `bitops`). It also mixes the halves of addresses that
  are stored one after the other;
- can take unrelated bytes of the ROM for a jump table that was copied to RAM
  (`kirby` at `00:2F33`, `harvestmoon` at `00:2077`);
- does not have the corrections that came from playing listings in SameBoy: the
  operand of `stop`, sums that are more than a byte, stores to video memory that the
  screen blocks, code that leaves its callers behind, computed calls in the middle
  of a scope, stored pointers whose halves belong together, jump tables with the high
  byte first, and jumps that choose between two tables.
- calls some things certain that are not: what is behind a pointer after a store
  through another one that can be equal, what a loop counts while it polls the hardware,
  that two readings by one instruction in an executed loop or call are the same,
  what a cell holds at a call after a pointer may have hit it, and jump targets that only an
  earlier search found or that come and go (`outdated`, `swing`). If copies of a jump say
  different things about a target, it lists what the last one says (`anyorder`);
- mixes up what a loop read in this round and in the one before when it works out the
  targets of a jump, keeps what is behind a pointer when the RAM bank changes, and takes a
  cell for unchanged after `di`, or after a call in which an interrupt could come
  (`aftercall`), although a handler may have changed it;
- puts the wrong halves together if two addresses are stored one right after the other
  (`inorder`), and does not notice that an interrupt can come between two halves
  (`interrupted`);
- expects hardware registers to give back what was written (`tests/roms/readback.asm`), and
  the RAM of an MBC2 to have whole bytes and 8192 of them (`halfbytes`). It knows that
  `$E000-$FDFF` is `$C000-$DDFF` once more, but not for computed addresses or the bank that a
  Color has from `$F000` on (`echo`, `echobank`), nor that a cartridge can have no RAM (`noram`),
  and takes the stack to be in RAM even if it is known to be in ROM (`romstack`, `somestack`);
- takes what a call leaves behind for certain although other code returns to the same place
  with something else (`comeback`), and the registers of one task for those of the other
  (`twotasks`), and does not know that another task can have stored an address (`taskword`);
- does not notice that a store through a pointer can enable an interrupt (`latemask`);
- goes on in bank 1 after one instruction where a small cartridge has bank 0 at `$4000`
  (`bankzero`);
- can miss code without saying so. It takes code that calls a routine with a table behind the
  call for data, if the table is none that could be code (`nested`), or if something else stands
  there, such as a text (`textcall`, `skipargs`). It loses the address that
  a routine pushed by hand before it jumped to another one that was only found later
  (`pushedback`). Of several routines that one `ret` runs in a row, only the last one stays
  (`chain`). It takes code that starts with `rst $38` for unused space (`filler`). It forgets
  the first checks on a path with more than 24 (`manychecks`). It does not find routines whose
  addresses are behind texts of different length (`scenes`). If a table is in another bank
  than its targets, it looks for its end in the wrong place, and then takes nonsense behind it
  for more targets (`otherbank`). It does not use rows of `jp` instructions as a table
  (`jumprow`), or read the entries that are missing between others if they are wider than an
  address (`gaps`). It does not see that a cell can be different when a call returns a second
  time (`between`);
- says that code never runs if all ways there contradict themselves, even if they start in
  code that is only a guess (`guessedway`), and that a call never returns if it does not know
  where the `ret` of the routine goes (`openreturn`);
- does not follow a return behind the data after a call if other code runs before the `ret`,
  or to an address that the routine has written over its own return address, and says that the
  program never takes this (`databehind`, `farcall`, `saved`). It takes a single byte for a
  call before an address, also if it is the operand of something else (`operand`). If it
  executes a call and that ends at an address that the routine has pushed itself, it forgets
  the call, and says that it never returns (`inside`), or misses the code behind data after the
  call (`insidetext`). If a `ret` finds an address that was pushed several steps earlier, it can
  miss the code there, or that this path leads there too (`chosen`, `stub`, `after`, `latejump`,
  `latecond`);
- loses returns, and with them the loops around the calls. Then it calls values certain that are
  only right the first time. It takes the address of a `ret` that several paths share for a saved
  register, and says that the program never gets there (`sharedret`, `roundabout`). It does the same if the
  bank of a far call was selected again just before the `ret` (`farback`, `movedback`). It gives
  up on a jump table if the index can come from too many places, although the program masks it
  (`masked`, `hiddenstore`). If it does not know how much is on the stack, it takes every `ret`
  for the end of the routine that pops something read from memory, also an address from a table
  that was pushed just before (`commands`);
- does not have the rules in the next section. It never finished `molemania`, and it crashes if
  a routine returns to its own start (`ownreturn`) or one `ret` runs thousands of them
  (`longchain`).

## Trying every value

`Arena::mk` applies the rules, then `settle` works out what is left for every value
of its symbols, 256 at a time (`Trials` in `expr.cpp`). If it always gives the same
number, or always the same as one of its own parts, it is replaced by that.
`Arena::possible` does the same for conditions that have to hold together. The limits
are 16 unknown bits and 64 nodes. Most trees are settled by the first 256 values, so this
takes hardly any time. Conditions beyond that go to `Arena::solvable`, which turns them
into a circuit for the solver in `sat`. Only its answer "impossible" counts; after 400
conflicts, or if there are more than 400 nodes, it says "possible". Conditions that large
are rare: of five games it was tried with, only the listing of `X` changed.

Four things to know before changing it:

- Trees that belong to calculating with a word a byte at a time are left as they are,
  even if they are known: halves, the carry between them, and a high byte with that
  carry added (`belongs_to_word`). When `lo(HL + 1) - 1` became `L`, or `hi($9800 + x)`
  became `$98`, the halves of pointers could not be put together again, and
  `drmario` had 112 unknown addresses in place of 33.
- A symbol for something that was read is named after the instruction, and in a copy of a
  routine that is walked inside its callers also after the copy (`Arena::in_copy`).
- In code that is executed (`run_from`) every reading first gets a name of its own
  (`Arena::reading`). When the run ends, `name_readings` names those that are left: the
  first one of the loop itself is called what it would be called if the loop were
  walked, and all others get a number (`Arena::repeated`). The same run always gives the
  same names, or the analysis would not come to an end.
- A loop that polls the hardware is passed by in executed code if the number of rounds
  does not matter. `same_every_round` sees that for the simple ones. For the others
  `one_more_is_the_same` executes another round and compares: storing a byte again until
  the screen lets it through is fine, counting is not.

## Going back in time

A symbol means the last time that something happened: the last round of a loop, the last
call from some place. `solve` works out a jump by going back along the paths, and that
moves the point from which "last" is seen. `B` in this round and the `B` that the round
before has left in `D` have the same symbol, but they are not equal. So every
`Alternative` numbers the points in time that its symbols are seen from (`frames`). Going
back through a symbol gives everything that can have happened again since then a new
number; only what certainly happened earlier keeps its own (`is_older`: its scope
dominates the one that is left). The number is part of the symbol (`Arena::in_frame`).
All trees that are kept have the number 0.

A frame also knows the call through whose end it was entered. At the start of the routine
the search goes back to that call and to no other. Otherwise the two halves of an address
that a helper works out, like `rst $08` in `Kid Dracula`, would come from different callers.

Later values are replaced before earlier ones (`rank`), because a condition only counts while the
address depends on what it is about. This includes a cell that an interrupt can change: if it was
read before two paths met, or before the call that they are in, then the paths come first. They
can say whether adding that number carried. If the read was replaced before that, the slots one and
two pages further on would count for every index, too (`carries`).

If the search for a jump's targets does not get to its end, it runs again with `by_checks`.
A byte that was read through a pointer and then checked now counts as anything that passes
the check, also where the check is only of use after a step back (`checked`).

`find_targets` then turns the values into targets. If the search ended early, `fill_gaps`
reads the entries between those that were found. If targets overlap because the index could
be anything, `row_of_jumps` keeps those that are jump instructions in a row.

If a single byte decides where a jump goes, the search ends once there is a target for each
of its values (`rows_of_a_byte`). If there are too many ways to follow, `Solved::rest` has those that are left. If the sets
in `values` know nothing about the jump as a whole, `finish` asks them about each of
these instead.

A search that did not get to its end can have found values that the address never has. When
it goes back around a loop that looks for the end of a text, it drops the test, because the
byte that is tested is not part of the address, and then the text could end anywhere. If the
sets know all values and each of them is code (`Found::fits`), they replace what was found on
the paths (`Jump::by_sets`, `scenes`). If they do not, all that was found that way are
guesses: the jump comes after the loop, so it only sees what the last round leaves, and
nothing says which one that is (`Solved::rounds`, `lastround`). Otherwise the bytes of a text
would be certain code. That does not hold for a jump inside the loop, which goes to what
every round gives (`everyround`), or for an index that the loop counts up, because the table
says where that can lead. If a counter ends the loop, the sets have every round as well,
because they do not know which values belong together (`Solved::any_round`, `counted`). If
the loop tests what it moves, or the byte there, they do (`tests_itself`).

If there are too many ways to an index, but the program masks it, every value that the mask
lets through is tried, wherever it comes from (`by_masks`, `masked`). The mask has to leave few
values before the table is read. That a table repeats itself says nothing about the index
(`nextstate`). It can be more than the index ever is, but the sets do not replace this: they
only know what is stored by code that was found, and a target that is left out because of them
can be what leads to the rest (`hiddenstore`).

A jump can take its address from a record, such as a scene with a text and a routine. The
program finds the record through another address, so these slots are no table: there is no end
to look for, and nothing between them to read. If all values are known and each of them is
code, `find_targets` takes them as they are.

If the program works out only the low byte of a slot, next to a known high byte, it is a table
after all, and `Solved::starts` says where it starts. What lies behind its end is left out, and
then the list is not certain (`behind`). After a carry the slot is in the next page. The sets try
all values of `h` with all of the index, but `h` is one more only with an index that had the
carry (`Values::ways_to`, `carrytable`). Otherwise what lies in front of the table counts, too.
If the index is not known, each table that the paths bring is read to its end (`twopages`).
The sets can lose which slot a value was read from, for example if the bank is not known. If such
a table ends where code starts, only the values of its entries count (`secondpage`). That code
must be there without any target of this jump (`code_without`).
How long a row is comes from the slots that were found, if that is 8 bytes at most. If a single number
selects the row, its factor in the address says it (`table_stride`): then rows of 16 bytes work, too,
and all of them are one table (`knownrecords`). Taken for a table of addresses two bytes apart, the rest of each row
gave targets that were likely, and real code that was only a guess gave way to them (`bigrecords`).
The start of the table is found as well if the program works out both bytes of the address by itself.
The index is in a sum several times then (`Arena::terms`). Such a table also ends where the code
starts that one of its rows leads to (`ownrecords`).
If the bank is not known, the same slots are read in each bank that is possible. Only one of these
tables is there, and if not all values are known, nothing says which: all targets are guesses then.
A bank where no slot leads to code does not count (`wrongbank`). Fields of records that can be anywhere
are no such table: each can be in a bank of its own (`records`). Neither is one that starts below
`$4000`, where the bank is known (`edgetable`).
Whether there is code at an address is tested by reading on from there. What stands behind a call
depends on the routine that is called (`Behind`). If it uses its return address, its own ways out show
what it does with it, before it is walked inside its callers (`find_behind`). If it always goes on a
fixed number of bytes behind the call, there has to be code (`skipargs`). If it jumps to an address
that it reads there, there have to be addresses. Otherwise anything can stand there, such as a text up
to its end, and the test is over (`textcall`). A routine that was not walked yet counts like that if
its instructions take the return address from the stack and it never simply returns
(`takes_return_address`): a target can hold the only call of it.
With an index that starts at 1, the program computes with an address in front of the table. If the
rows have more than two bytes and a routine starts and ends in the first one, the table starts
behind it (`routine_before`, `fromone`). If the code goes on there, the table is over.
If nothing says where a table starts and the slot can be any address, slots are found all over the
ROM, and one word in a few looks like the address of code. If that are less than half of them, they
are left out like computed addresses that are mostly nonsense, and the jump says so (`luck`). As
likely targets they led to code that was called certain, and to more jumps of the same kind.
None of that speaks against an address that certain code stores as one number in the two cells that
the jump reads (`stored_whole`, `wholeword`). But if such a number is no code, the cells are also
used for something else, and it counts like all others. If the bank can change, the same code has to
store that, too (`withbank`). A target cannot be the only way to the code that vouches for it:
`doubts` counts it as a guess until that code is reached without one (`Jump::stored_by`,
`selfmade`).

Each pass searches again, and what it finds is added to what is there. A first search knows less:
a table can seem longer than it is, because the code behind it has not been found yet. A later one
can have to give up where the first did not, because there are more values now. So what is listed
at the end need not be what the last searches say. `review_targets` compares the two, once nothing
else changes any more (`Jump::latest`). If one of the last searches tried every value and a target
is none of them, it goes (`Jump::ruled_out`). Otherwise it stays, but is likely at most
(`Jump::UNCONFIRMED`), and the list is not complete. The listing says how many targets there are
for which only an earlier search speaks (`outdated`). A target that the last search still finds,
but only guesses, does not count less than one that it does not find at all (`planted`): it stays
likely, too, and the listing says how many are only a guess in the last search. To make all of them
guesses would be stricter. In
`Kid Dracula` a third less code counted as certain then, and an eighth less of what ran.
To take all of these out would lose real code (`lookups`), also where a search is complete: that it
names a value, but not as a target, is only a rule of thumb about tables.

The listing joins the copies of a jump. A target counts as what the copy says that is most
certain, because each copy speaks for calls that can happen (`anyorder`).

## Returns with another stack pointer

A `ret` normally goes back to the call that came here, and what the routine leaves behind is
its summary. If the stack pointer was loaded from memory before, it goes to wherever that
other stack says, with the registers that it has now. `Jump::switched` marks such a return.
Other code has run in the meantime, so every cell that anything stores to (`others_write`)
can be different. `in_tasks` has all that is ever stored there. That holds for the whole
program, so it is forgotten again if no such return is left, because the code around it turned
out to be none (`notask`). An address in two cells is then one of all that are stored there, or
half of one if a task switches before it has stored the other half (`both_halves`, `taskword`).
A switch between two reads, or by a handler, can mix two addresses. As with interrupts, a jump
gets a note (`find_mixed`, `preempt`).

`longjmp` in C returns to the place behind a call of `setjmp`, a second time. No edge leads
there, because the place belongs to another routine, and what `setjmp` returned with is not
true any more. `find_reentries` collects these places. `enter_again` turns what does not have
to be the same there into symbols (`_now@`), wherever the walk gets to one of them after a
call. `also_stored` gives them the values from both sides. The stack pointer and the return
addresses are certain: with others the routine could not go on.

A task switch returns to the task that is next. Its registers are those that the other task
had when it switched, unless the routine restores them from the stack. So what the routine
did not set to a number becomes a symbol at its return, and callers get what any caller had.

## Where a `ret` goes

A `ret` goes to whatever is on the stack: a return address, an address that was pushed by hand,
or something else that the program has put there. On a path that the program never takes, it is
often a register that was saved. Nothing says so for certain. `judge` decides what one address
is, and it is the only place that does. The first of these that fits counts:

1. `Own`: the return address of the routine.
2. `Address`: an address to return to. The routine was already entered with it (`trusted`). Or
   it lies where an inlined call has put its return address (`in_place_of_return`), so the
   routine has replaced that: `pop hl`, read the data behind the call, `push hl`. `Func::slots`
   knows the place, so it does not matter how much other code runs before the `ret`. Or a call
   is right before it: `follows_call` asks the code that was walked (`calls_before`), and only
   if there is none the bytes. Or a jump of the routine is right before it, so nothing else
   leads there (`follows_dispatch`).
3. `Reset`: code that first loads a new stack pointer.
4. `Computed`: the address was pushed just now, or it is not a number and lies where a call has
   put its return address, for example an entry of a table there. That is a jump to a computed
   address, and is solved like one.
5. `Replaced`: the routine has changed its own return address (`in_own_place`), like a far call
   whose caller leaves the address in RAM. Only the callers show where it goes, so the routine
   is walked inside each of them, and then this is one of the cases above.
6. `Computed` again: code is known to start there (`starts_code`), so the address was pushed by
   hand in an earlier step, for example before a row of comparisons that jump to code with a
   `ret`.
7. `Saved`: none of these. It is not followed.

If the paths differ, each address is judged alone, and some are only numbers that were saved.
Such a number is only a `Reset` if a scope of the program itself starts there: empty space and the
header lead to the start, too, and a number can happen to be the address of an instruction in the
middle of the start code (`noreset`). In one game, copies of all its
code hung on that. The logo in the header has bytes that would be calls, so `follows_call` leaves
the header out.

Two cases are settled in `ret` before that. A stack pointer that was loaded from memory is
another stack (see [Returns with another stack pointer](#returns-with-another-stack-pointer)).
And if it is only not known how much is on the stack, a word that was read from there is taken
for the return address: pushes and pops are assumed to balance. That does not hold for a word
that was pushed just now, such as an entry of a table, unless it was taken from the stack
before (`commands`), and not if `follow_paths` finds where every path leads. If it does for some,
only the others return to the caller (`evenly`).

Flags in the low byte show a `push af`, so they are never an address. If the bank is not known
at the `ret`, it is that of the code that made the call or pushed the address. A routine can
also move its return address to another place on the stack. Then calls that this routine makes
show in which bank there is one that returns there (`after_own_calls`, `movedback`).

Routines often share their last instructions. Then what the `ret` finds depends on the path, and
`judge` says `Saved` although it is a return address on each of them. So `popped_words` goes
back to where the paths have met, up to 10000 steps and 500 addresses, and `follow_paths` lets
`judge` decide for each of them. Without that, the loop around such a call is not seen, and what is true in its
first round looks certain. It also finds the return address again if a target that was rejected
later had seemed to change it (`recovered`).

New code can change the answer. `learn_calls`, `look_again_at_returns` and `find_shared_returns`
walk the scopes again for which it has, after each pass (`latecall`, `latejump`, `laterway`). How
they come to an end is [below](#how-the-analysis-comes-to-an-end).

A shared `ret` can lead back to where its own paths meet: a routine that pushes its own address
twice runs three times (`roundabout`). Then what the `ret` finds depends on where it has led
before. A scope has no edges while it is walked, so `popped_words` gets those from the last time.

All calls through one helper can come back through the same `ret`. Then every one of them is only
found when the one before it has come back, and what is known at that `ret` can look the same as
before. So `process` compares the addresses, too. It took a pass for each call to notice one more
(`manycalls`). In one game, the calls in a routine were lost and found again at the same time,
one per pass, and that never came to an end.

The listing says what is known:

| Text | When |
|---|---|
| no text | it ends a call and returns behind it |
| `to ...` | `Address` anywhere else, or the targets of a `Computed` one. If the copies of the code differ, all of them are listed: `in 2 of 3 copies: ...` if it simply returns in the third (`somecopies`) |
| `destination unknown` | nothing was found, but the paths are too many or differ in how much is on the stack, or only the callers know |
| `not all places that it returns to are known` | the same, but some were found |
| `on other paths it returns to something not known as a return address: ...` | a shared `ret` whose paths are all known, but `judge` says `Saved` for some of them |
| `returns to HL_in, which looks like a saved register: taken for a path that never runs` | `Saved`, and it is what `push` saves |
| `returns to $4E00, not known as a return address: either never taken, or code is missing there` | `Saved`, and it is anything else |

They come after `lane ends:`, or after `if it returns:` if the `ret` has a condition, because the
code behind it goes on (`condret`).

A call that is executed (`run_past`) can also end at an address that the routine itself has
pushed. Its own return address is still on the stack then, so the rest is walked in the frame
of the call. Only that shows where the return address is, if the rest changes it (`insidetext`).
Walking all of it would need a copy of the routine for each call, and there are
only so many (`MAX_COPIES`).

A new task starts at an address that the program puts on its stack by hand. Mostly it cannot be
proven what is on that stack later, because the tasks use it. Then `Values::planted` takes the
addresses that are stored where this return can find them, as a guess. If they come from a table
in RAM that nothing is known about any more, it takes the bytes that a loop copied there
(`copied_words`, `tasktable`). All of them must be code.

Which bank such a task finds often cannot be proven either: one task that waits while it has
another bank selected is enough. Then it is the bank that is selected where the address is
stored, if there is only one number that it is known to be there (`known_bank`). The return then
says `assumes that new tasks start in bank ...`. Without that, a jump in such a task went to code
in all banks, or the search for its targets ended before it came to the right one. If no bank is
known this way, an address in switchable ROM only counts if just one bank has code there
(`lookalike`).

Such a task is a routine of its own (`start_over`). As a part of each routine that switches to it
there would be several copies of it, also in the one that tasks call to wait, and the search for the
targets of its jumps would go through all of them. Where a call returns to is not walked as the
target of such a return, but where a task starts is, even if the byte before it looks like a call
(`lookalike`).

## Which stores count

`Ranges::few` decides whether a store through a pointer counts as one that can hit each
of its cells: up to 8192, or 256 if they are an estimate. Both halves of the analysis
use it, the walk along the paths and the sets in `values`; when they had limits of
their own, a store to 2048 cells was seen by one and not by the other. Addresses that go on
from work RAM into its copy for more than a page do not count there either
(`Ranges::leaves_work_ram`). The start and the length of a loop are not known together, so a
routine that clears memory seems to run far into the copy, and would hit the variables at the
start of work RAM (`pastram`). `Leads` says
where each computed address can lead, and which ones can lead to more than that. A cell
at a computed address stays certain after another store only if `State::may_meet` rules
out that both are the same cell. `Analyzer::handed_over` is what a caller really gives
to a routine: what it stored, or a symbol if a store through a pointer can have changed
it since.

`Handlers` says which interrupt handlers write to a cell or behind an address, and which
registers they leave changed. `State::arriving` tells which interrupts can come at the
moment, from `IME` and `IE`. If `IE` is not known, it has at most the bits that anything in the
program stores there. Many programs save `IE`, change it and put it back, so that depends on
itself: `find_enabled` starts with the numbers that are stored and adds what follows from them, also
through the cells where `IE` was saved, until there is nothing new (`saveints`, `otherints`).
A store through a pointer counts as well (`latemask`), but not if it is only an estimate where the
pointer leads (`aboutenable`), or if it could be on every register from `$FF00` to `$FFFF`
(`Ranges::can_enable`, `untilequal`). If it can be what a cell held before anything was saved there, or it
comes from RAM of the cartridge, it can be anything (`Values::may_be_old`, `startvalue`,
`startsaved`). When fewer interrupts can come, `stop_expecting` marks what their handlers write as
changed (`State::blurred`); after that, a cell keeps the value that was read first (`State::load`).

In the first passes there is wrong code, and code whose callers are not found yet. That can seem to
enable any interrupt. And until `find_enabled` has run once, a store whose value is not worked out is
taken to enable all five: a handler that only turns up late makes much untrue that was found before.
`withdraw_handlers` takes out the handlers that nothing enables when everything else has settled
(`gonehandler`), each of them twice at most. If such a handler enables its own interrupt, it stays.

If one way out of a handler restores a register, only code that is certain can say that another
one does not (`Analyzer::loses`). A wrong target in a handler would otherwise make everything
unknown wherever the program waits. The listing names such registers at the top. If it is not
known where a handler returns to, it has no summary, and everything that it stores on any way
counts (`openend`).

A routine can contain a jump or a `ret` whose targets are not all known. Then it can
return in a way that was not found, and what is known of its other ways out says nothing for certain
about what its callers find afterwards. `find_open_ends` looks for these routines when nothing else
changes any more, and `doubt_results` makes `Vol` symbols of what a call of one leaves (`lostway`).
A `ret` that seems to take a saved register from the stack counts as well, and so do a list of
targets that is not complete, unknown code in RAM, and a call from which no way back was found
although there may be one (`lostends`). So the listing only says that a routine never returns if
all ways through it end somewhere else for certain (`openreturn`). A table is no such list if nothing but the index has no limit,
and every slot that it can get to holds code, up to the end of the table (`Jump::is_whole`,
`openindex`): it is taken as a whole, as its `Likely` targets are taken for code.
If certain code makes a call and no way back from it was followed, although there can be one, the code
behind it can call any routine with other values, and store others in any cell. So `doubt_callers`
says at the end that no list which depends on callers or cells is `complete`, unless every value that
the index can have at all is there (`Jump::cut_at`, `cutcall`). If the routine reads a table behind
the call, no code is missing (`tablecall`). All this says nothing against the ways on that were found,
so the routine with the jump is not open because of it.
The search for targets still tries what was found, but no list that rests on it is `complete`
(`AFTER_CALL`), and an address made from it is an estimate. Before, a routine whose second way out
was behind a `push bc; ret` that no search could solve returned without carry in all its callers. A
routine that is open for the second time stays so, or this might never end.

What a routine stores counts as known where it was called (`apply_one`), but not if a handler or
another task can have changed the cell before the routine came back (`aftercall`, `taskturns`).

Cells in switched RAM (`Banks`) have the number of their bank in the key. `ANY` is the bank
that is selected at the moment if that is not known. A store to it marks the cells of all
known banks (`KNOWN`, only in `blurred`), and a store to a known bank forgets the selected
one, as they can be the same. `switch_bank` forgets everything in the selected one. If a
routine or a handler selects the first bank again before it ends, only what it stored has
changed (`without_switches`): a store leaves a mark under the number of a bank, a switch does
not. Code that is executed stops at such a switch, so that this can be used. The
sets in `values` do not tell banks apart.

`values` looks up what a cell holds among everything that is ever stored in it. A cell that
no handler and no pointer changes is instead followed along the paths, like a register
(`Values::follows_paths`). So a scratch cell that is an index in one place and a counter in
another does not mix the two. In a large game that can be a symbol for every routine that
leaves the cell alone. From `MANY_SETS` on, a cell with many symbols is looked up among
everything stored in it after all, and what is far up the stack of a routine that seems to
call itself is unknown. Both are right, just less exact, and the summary says how many
there are. It also says so if that was only in an earlier pass, because the targets that a
jump got there stay, but are likely at most.

The halves of a value that is too long to repeat (`H_long`, `L_long`) are one number as well
(`Values::word_of`), and a long address that depends on little is computed for each value of
that (`Values::each_value`). Taken apart, they make addresses that do not exist: a store to one
of 16 slots seemed to reach the code in RAM that leads to it, so that this code was uncertain, the
store with it, and then the code certain again, until the limit for bytes that keep changing
(`longhalves`, `longknown`).

Two cells that are stored together are also looked up as one word, so that the halves of
two addresses are not mixed. A store that hits only one of them still counts:
`changed_halves` puts its byte together with everything that the other cell can hold
(`onehalf`, `shifted`, `apart`). That also holds if only a pointer stores the whole word
(`pointedword`). It first collects the bytes of all pointers that reach the
cell. One product for each pointer gives the same, but it used up `MAX_WORK` in `molemania`,
and the addresses that were left counted as unknown. If that limit is reached now, the
summary says so.

A store only counts for the cells if its addresses are few enough (`Ranges::few`). A set that
grows for too long is taken to go on until the end of the memory it is in (`widened`), but not
the set of a pointer: that only follows what the address is made from. Otherwise a pointer that
goes through one page seemed to be anywhere, and a jump did not count what it stores, although the
listing said where it leads (`stepbystep`). Stores that really are at too many addresses are left
out, and the listing says at its top that jump targets are based on that, too.

`Analyzer::words` finds out which halves are there at the same time. While a scope is walked,
`Between` notes what can happen between two stores: which interrupts can arrive
(`State::exposure`), what the code reads itself, and where it calls something or waits. So
the words are known after each store, in order. One that is stored over at once counts only
if the code itself can see it in between (`inorder`, `slots`). If only a handler can, or if a
handler that stores the whole word can come between its halves, `find_mixed` notes that. The
same goes for two reads (`Between::whole`): they belong together if at the second one the
first cell still holds what was read there. It does no harm if a handler changes only one of
the two cells, because then the word really was there at one of the two moments. A jump that
depends on a word that can be mixed gets a note (`Solved::half_changed`, in the sets
`Values::mix`), but only if the mixture is not among the values anyway (`interrupted`,
`anybyte`).

What a handler leaves in both cells is one word (`both_halves`). If there are several ways
through the handler, the words that are stored on these ways count (`otherway`), but only in a
second search that has to get to the end (`solve_target`). In large games it does not, and it
found less than the first one, for example in Kid Dracula. Ways that lead through a guess do not
count (`run_by_handlers`, `behindguess`): a handler that calls the start of an unknown bank seems to
run the main program if that is in one of the banks, and then every address that is stored anywhere
came to each far call. The jump gets a note instead. A routine
that is called after `di` can also find what a handler left before. `handed_over` does not
count that, and a jump only gets a note (`handler_came_before`, `afterdi`, `passedon`): in
`harvestmoon`
these values took away the limit of a table, and what was found that way was mostly no code. A
byte that goes through a pointer to one of the two cells, and never to the other, is put
together with everything there, too (`Words::by_pointer`, `halfbyte`). What is stored alone
without a pointer is put together with what pointers store as well (`lonehalf`). A pointer that
can hit either of them (`Words::either`, `eitherhalf`) only gets the jump a note: in an
interpreter such a pointer can seem to reach the very cells that hold it, and the mixtures then
hid its real targets. A loop that goes on from cell to cell is taken to change both, unless it
calls something or waits for an interrupt on the way (`lookbetween`).

What a pointer stores has no number of a RAM bank. Whoever looks for the halves of a word that
is in a known bank has to look under both names (`Analyzer::in_any_bank`, `bankword`).

A routine that is executed outright can store through an address that it read in the same run. No
list says yet where that leads, so from then on every cell can have changed (`Log::astray`,
`runastray`). What `pop` takes from the stack does not count.

What was stored through a pointer is reused when the same address is read again. That is
wrong if the pointer can lead to a register that does not give back what was written, to
video memory or to ROM (`can_lose`, `regptr`). `Leads::fleeting` lists such addresses for
all code, because the scope that reads need not be the one that stores. If more addresses
turn up in a later pass, that code is walked again. A pointer that can lead to ROM as well as
to RAM does not count (`maybenull`): in World Cup Striker the pointers to objects can seem to be
zero, and without the values behind them code was missing.

The RAM of an MBC2 only has the lower half of each byte. In `State::mem`, in the sets of
`values` and in everything that is handed over, such a cell still holds the byte that was
stored. Only a read takes half of it: `half_kept` in `State::read` and in `expand`, and
`lower_halves` in `Values::fetch_all`. An address that can lead there among others is in
`Leads::halved`. Two such cells never count as one word (`halfbytes`, `halfjump`). A stack is
never there, whatever its pointer could be: no program could return from it (`halfstack`).

The summary of a routine takes its stack to be in RAM, since what it pushed is what it pops
again. That is wrong if the caller has its stack in ROM, say (`romstack`), or so close to the end
of high RAM that the callee's part of it is in the registers (`lossystack`). `Log::stack` notes
how far from its first stack pointer a routine stores. `calls_off_ram` adds what it calls, and
looks for calls where the stack pointer is a number and `can_hold_stack` is false for one of these
cells. `follow_stacks_off_ram` has them walked inside the caller, between two passes and only in
certain code, like `inline_stack_tricks`. With a known stack pointer, `State` does the right thing
by itself. The calls that are left are named in the summary: those in guessed code
(`guessedstack`), and those of a routine that has too many copies already. A routine that stores
nothing on the stack keeps its summary (`longchain`). In ROM not even the return address is there,
so such a call is a jump, and `ret` goes to what is there (`enter_call`). Elsewhere it is taken to
be there (`lost_address`), or the program could not go on.

Where several ways meet, or after a call, the stack pointer can be a symbol, and what is pushed at a
symbol is what is popped there again. `find_stacks` works out in every pass where such a stack can
be. If that is a single place without RAM, the scope is walked with the number instead (`stack_of`,
`somestack`). If only some of the places are not in RAM, the push is named in the summary, the
return says `the stack can be outside of RAM`, and its list of targets is not complete
(`doubt_stacks`, `maybestack`). An estimate counts only if none of it is in RAM.

What lay at such a symbol before (`Init` with a symbolic key, `[SP@00:0150]_powerup` in the listing)
is not new memory: the program can have stored it there under another name. So `Values::sources`
looks it up like any other read through that address (`oldstack`).

A cartridge can have no RAM at all (`Rom::has_ram`). Then what is read from `$A000` to `$BFFF` can
be anything, and is something else each time, like a hardware register (`Rom::has_cell`, `noram`).

Some cells have several addresses: those of an MBC2, and most of work RAM, which is there once
more from `$E000` to `$FDFF`. The first address stands for all of them before there is a key
for the cell (`Rom::first_address`, in `State::key_of` and `Analyzer::plain_cell`), and
`Values::leads_to` asks the other way around. What a pointer holds is not changed, so the listing
says `at $E104` where the program uses that address. Behind the last cell of such an area comes
another one than the next key says, so the two never count as one word (`Analyzer::can_be_word`,
`echo`, `echobank`, `echojump`). Only the search along the paths does not read the copy of work
RAM (`Op::Load` in `eval.cpp`): when it comes there, it has mostly joined two halves that never
belong together, and what lies there would count as a table. The list stays open (`echopair`).

A loop that clears such an address leaves half of it for a moment. A jump does not count these
halves, and the zero itself, as evidence that its values are no addresses
(`drop_half_cleared`, `cleared`). That only holds if it explains every value that is no code.
And the addresses that are left have to be fewer than their different high and low bytes
together: two bytes that have nothing to do with each other come in all combinations, and
their halves look the same (`mixture`). Without these two conditions, `X` and `harvestmoon`
got long lists of false targets. The rule is not for `ret`, which takes its address from the
stack.

A set with many gaps is stored as fewer, longer runs. It still knows the bits that all of
its numbers have in common (`Common`), so a pointer to every eighth byte stays one.

`Report::find_assumptions` goes along the paths once more at the end, to find the reads that
are only right if a store with an unknown address missed them.

## Loops

`Values::around_loop` calculates where a pointer goes if it moves by the same amount
every round and something counts the rounds. For all other loops,
`Values::through_loop` goes through the scopes of the loop with numbers: from every
value the pointer and the counters can start with, along every way that the
conditions allow, until nothing new turns up. A condition on something else holds if
any known value of that allows it. A loop can also count only the low byte of an address, for
`ldh [c], a` or because the cells are on one page. `Values::low_bytes` are the bytes that are used
like this, if the upper half is `$FF` or comes from a caller (`lowhanded`). Without it, every such
loop could reach `IE` (`lowloop`). On a page of work RAM they are not followed: a store with an
index that nothing limits is recognized because it can be all of the page (`only_in_general`), and
in steps of four it would not be (`stepindex`).

It gives up after 65536 steps, or if the pointer depends on something unknown. It also
does if the pointer leaves the memory it started in and something unknown decides
when the loop ends: that could be anywhere. A loop that took too many steps three
times is only tried once more, when it is about to become an estimate. While something on a
way back has no values yet, the loop waits for them. If nothing else changes any more, there
will be none, as for a cell that the program never stores to, and `spread` goes on with the
other ways (`idleway`, `neverset`). A test of such a value can then go either way
(`Values::waited`, `nevertested`). Otherwise the pointer would seem to stay where it started,
and a list of targets that it leads to would seem to be complete. All of this
has a budget of its own (`MAX_LOOP_WORK`), so that it cannot use up what the rest of
the analysis needs. Only if a loop is given up the addresses are an estimate
(`widened`). An example is the search at `00:0486` in `kirby`: the end of the table is
only recognized if `[$D03B]` is not `$FF`, and nothing in the program rules that out.

A loop with a second way in, behind its start, can count everything around it as its own as well:
the larger loop that it is in leads to all of its ways in. Then no value comes from outside, and
it is an estimate, too (`midloop`).

One bad start is enough for that. Programs often find a script or a text through a table of
addresses, and nothing says how large the index can be. What would be read behind the table
leads anywhere, also into RAM, where the end of a text is never found. So a table of pointers
that starts at a fixed address ends where the first of the things that it points to starts, if
all entries before that lead behind it (`Values::table_of`). This is no proof. A set that
depends on it is marked (`Ranges::cut`): the listing says `at about`, and targets are likely at
most. Loops and jumps can still work with it, because its values are not just a range.

## Code in RAM

`collect_ram_code` finds out what is ever stored in each byte of RAM that could be code
(`RamByte`): the numbers, and whether there is anything else (`more`). The content of another
such cell counts as what can be in there, so that a handler that is saved and put back stays
known. `code_byte` says what an instruction is made of: what the way there has stored, or the
only number there ever is. Nothing else is certain.

What guessed code stores is collected apart from the rest. `find_real` finds the code that is
reached without a guess, and `stored_code` runs twice, for that code and for all of it. A byte that
real code has put a number into keeps what the first run found. The numbers that only the second one
adds are in `RamByte::guessed`: they are followed, but only as guesses (the operand of a branch
inside of a routine is not). If certain code has put exactly one address into a jump, that target
stays, even if the search finds nothing (`put_there`). Who stored something else is in
`not_counted`, and `Report::find_guessed_stores` names it. A store does not lose its say because the
code before it depends on uncertain code in RAM: otherwise a store could make itself uncertain, and
that would have no end (`behindcall`). An executed loop or call is judged by the copy of the code
that it is in: the same address can be certain on one way and a guess on another. Tests: `picture`,
`picturehook`.

- If only the operand is not certain, it is an AST like any other (`walk_patched`). Jumps and
  calls with such an operand are computed jumps (`JumpKind::Vector`). `keep_stored_together`
  only leaves the addresses whose halves were stored together.
- If the instruction itself is not certain, its byte is worked out like the target of a jump
  (`opcode`, `JumpKind::Code`, `find_versions`), and so is the byte after the prefix `$CB`
  (`bitops`). Each instruction it can be starts a *version*: a location in RAM has the number
  of its version where one in ROM has its bank (`in_version`). The condition on the way there
  says what the byte is. As the solver keeps it (`given_version`), the operand and the next
  instructions come from the same piece of code.
- What each executed copy left is remembered as a whole (`copied`). Two bytes that come from
  different copies can only be there together if one of the copies did not get to the other
  one's cell (`can_be_together`). Without that rule every mixture would be a version of its own
  (`overlaid`).
- A routine in RAM that several callers use is walked inside each of them if that says more,
  because a caller has often just put the code there.
- If it stays unknown, the scope is `unsure`. What follows is no longer in `certain`, and
  neither is what comes after a call of a routine that only returns that way
  (`find_unsure_returns`). Both ways to weigh code count that as a guess (`doubts`, `by_doubt`,
  `unsure`).

A loop that stores the same number in 16 or more cells in a row fills memory (`MAX_ALIKE`), and
so do as many stores without a loop (`unrolled`). If a routine stores a register that its
callers have set, their numbers count (`handed_numbers`, `handed`). So do numbers that are stored
through a pointer, if it is known well enough where that leads (`by_pointer_in`, `aimed`).
Of the address of some stores a whole byte is unknown, except perhaps for a few values that a
comparison rules out: `ldh [c], a` in a sound driver, an array with an index that can be
anything, or `ld [hl], a` where only `L` is known because `H` says which object it is. They
would make all code in RAM uncertain. Like stores of which nothing is known, they are taken to
miss it (`only_in_general`, `passed_by`), and the listing names one of them at the
instruction. The same goes for a store whose possible addresses are partly in ROM or in the
echo of the RAM (`has_false_addresses`): then not all of them are real, most often because a
table was read past its end (`pastend`). It only counts where nothing else is known to be
stored. An operand that was only ever cleared through a pointer is not certain to be zero:
that is often the place for something that is filled in later (`RamByte::cleared`). So is what is
left from clearing memory when code is put together there byte by byte (`builtup`). But a zero that
is stored right after the byte next to it was copied like that byte (`lowzero`). So a long stretch
of zeros at the end of a copy can begin with the operand of the last instruction.

A computed address below `$0061` is hardly ever meant, but one that stands in an instruction can be
(`plausible`). For a jump in RAM with several addresses it can still be a gap that is filled in
before anything calls it. `leads_there_first` tells the two apart: it collects what the code stores
there that is reached without this jump (`by_doubt`, `stored_code`). If that is only the address it
was copied with, the jump goes there the first time (`firsttime`).

False code can lead into a buffer whose data changes. So if control only gets to a place
through a guess and several instructions could be there, none is followed: each would be more
false code. If more than 24 other instructions could be within 32 bytes, the place is taken
for data (`is_changing_data`), and only the most likely instruction is followed, as a guess.
Not more than 16 instructions are followed at one address. If there are more, only the one
that was copied there is, if that is a single one: the rest is a variable at the same place
(`reused`). The listing gives the reason each time.

What this does not do:

- If a copy routine is called with one of several sources and lengths, chosen before a single
  call, its loop is not executed, because the number of rounds is not known. Then nothing is
  known about what was copied. Called from several places it is.
- The same goes for a copy that is written out without a loop and called with several
  addresses. Code that only gets to the RAM that way stays unknown.
- Code that a program puts together instruction by instruction, with opcodes that are
  calculated, stays unknown.
- That a handler may run while a copy is in progress is not considered.

## Results without effect

When everything else is finished, `Liveness` works out which registers, flags and cells can have
an effect after each routine returns. The others are left out of the lists of results, in the
listing (`returns`) and in the JSON (`results`). Nothing else uses this.

It goes backwards through the program. Something *matters* at a place if what it holds there can
reach a branch, a computed jump, the address of a store, or something that is stored in hardware,
video memory, sprites or RAM of the cartridge. The registers that switch banks and interrupts are
hardware, too. If `ld a, b` runs, `B` matters before it only if `A` does after it. So a value
that is only used to work out others without an effect has none either, also in a loop that only
counts for itself (`leftout`). For this the search starts with nothing and only ever adds
something. That is also why it ends: there is a fixed number of routines and of things that can
matter. `Wiring` says what an instruction makes of what. A test compares it with `State::exec`
for every opcode that does not jump or wait.

A routine is gone through by itself, and what comes out holds for all its callers: something
matters before the call in any case (`ALWAYS`), if a certain register matters after it, or if the
same thing does (`SAME`). So a routine that saves `BC` and restores it does not make `BC` matter.
Each call fills in what matters behind it, and passes that on to the routine: everything that
matters behind one of its calls can matter when it returns. The stack is followed for that, too.
Bytes on it are counted from the return address of the routine, down to 96 below and 31 above.

To leave something out is a claim, so whatever is not known reads everything:

- a jump or `ret` whose list of targets is not `complete`, a routine with an end that was not
  found, a scope that was given up. If the analysis was cut off, nothing is left out;
- a read at an address that is not known. If the address can be one of several, each of them is
  read, also where that is an estimate. A store ends something only if it is certain which cell
  it is, and in which bank;
- interrupt handlers, wherever `State::arriving` says that they can run. What they leave in
  registers goes to the code that was interrupted, and what they leave below its stack pointer
  can be found there;
- `DMA`, which copies 160 bytes. If it is not known from where, or a store at an unknown address
  could have started it, all of work RAM. The hardware cannot copy high RAM (`anypage`). The
  copies that a Color makes to video memory go on while the program runs, so what is there
  always matters;
- code in RAM. To run it is to read it.

The address of a store always matters, because another cell would change instead. That of a read
only matters if the value does. Time is no effect: a routine that waits by counting leaves
nothing behind.

What is said about a routine has to hold for all its copies, and wherever other code runs into
it. Routines that nobody is known to call keep all their results. The rest of what the listing
takes for granted is taken for granted here: that a pointer leads where the listing says, that a
stack is in RAM, and that stores through pointers do not change a return address.

One place that is not known can be enough to keep almost everything. If a handler could look at
anything while it has saved the registers of the program, each of them would matter wherever this
handler can run. So two more things are taken for granted, and the listing says so:

- Code that was not found, and a read through a pointer that can lead to a stack or somewhere
  else, do not look at what other routines have saved on that stack (`savedabove`). That is what
  lies above the return address that they find, and what is left below the stack pointer.
  What the same routine has saved does count, and so does everything if it has already
  taken its return address from the stack (`run_unknown`, `look_at_own_stack`). A read that
  can only lead to a stack counts as well. `DMA` from an unknown page is such a read.
- A stack does not grow into cells that the program uses for something else. `find_stacks` works
  out how far down it can get. If a routine can call itself, or a handler can interrupt itself, only
  time limits that. Then the stack ends above the next cell that is used at an address that is
  certain (`nohandlerlimit`). The analysis does the same: a cell keeps its value whatever is
  pushed. What can be on a stack always matters.

`recall` checks this if `SCRAMBLE=3` is in the environment. It plays the program twice, three
times over, with other buttons each time. In one of the two it writes garbage over everything
that was left out whenever a routine returns, in RAM over 128 cells at a time. The same
instructions have to run, and the same values have to be stored outside of work RAM and high RAM.
A play that ends early at an illegal opcode is named, because the rest of it was not compared.
After that it writes garbage over one result at a time that was *not* left out, for 200 of them
picked at random. Many of these change nothing either in such a short time, but if none ever
did, the check would be worth nothing. `WRONG=1` names them.

## How the analysis comes to an end

Each pass can find new code, and new code can change what is known. The analysis is
done when a pass changes nothing. In large games, false jump targets used to keep it
going: they lead to more false code, with more jumps in it. These rules prevent that:

- A jump table ends where code starts that is at least as certain as the jump
  (`code_starts`). If that code is itself a guess and the table goes on well, it is
  the code that is wrong.
- Code that overlaps other code is dropped if it depends on more guesses, or if the
  other code is proven (`doubts`, `out_of_step`).
- What leads to such code, or to an illegal opcode, is no code either, back to the last computed
  jump. That jump only loses the target, also if the target is walked inside its routine
  (`badcallee`). This stops at code that the program reaches without any computed jump: what is
  wrong there is not the fault of a target that leads there, too (`reached_directly`, `blamed`).
  In code that is a guess itself, a way that cannot be taken counts as one more guess
  (`neverway`).
- A `Likely` target that points into the middle of an instruction of code that needs fewer of
  them on the way is left out (`weigh_targets`, `instep`), once nothing else changes any more.
  After each change that is judged anew, so it comes back if what spoke against it goes away
  (`instep5`). If it was left out three times and is there again, it stays (`instep6`).
  Equally certain ways in both stay (`instep2`).
  Code after a call needs all that is needed to come back from there (`by_doubt`, `instep4`).
- If only the bank of a jump is unknown and more than four banks fit, only those stay
  that the routine selects or that are known to be code without a guess. It also selects what
  it reads from a cell where it has just stored a number, although a handler could have come
  between (`ownbank`). If it selects none, it is the bank from before the last call, as most
  routines restore it (`oldbank`).
  If the routine has none either, it is the only number that was selected before the calls on the
  way there, also in its callers (`selected_banks`, `callersbank`). If there are several such
  numbers, nothing is assumed.
  If every path to the jump has selected its bank like that, only these banks stay, however many
  fit, and also if there is known code at that address in another (`mainbank`). In one game the
  main program was there, and each far call got a copy of all of it.
  Then the list is not `complete` (`fixedbank`).
  That is for the address that the path has stored itself. An address from a handler or another task
  goes with the bank that is stored along with it (`banks_of_others`, `bankpairs`), and also with the
  one of the path if any code stores the address alone (`bankstays`). In one game each far call got
  the addresses of all others, but in its own bank, and the analysis did not come to an end.
  If the address is not known either and there are more than 32 targets, that holds for each
  address that fits in several banks (`anybank`). A far call whose caller nobody knew led to
  371 places in one game. The code there gave 200 more jumps as many targets, and the analysis
  did not come to an end.
- If code that is only a guess returns with a stack pointer that was loaded from memory, or
  that is a fixed address in ROM (`nostack`), what it finds there is not followed. In one large
  game each such `ret` in ROM led to 20 to 30 other places, as many as there are banks that fit.
- The same number is used if the search for the bank did not come to an end, but the table that the
  jump reads is known: then the sets are asked again with this bank, and the table is read on to
  its end (`waitbank`). What that finds is a guess. In both cases the listing names the bank.
- A jump inside a shared routine exists once per caller. A new copy starts with the
  targets that another copy has for the same table (`copy_targets`), and is then
  checked itself.
- Where hundreds of far calls return to the same place, merging their states took most of the time,
  and nearly always gave what was there already. So the states are kept, and it is only done again
  if they differ in something that is no symbol there yet (`merged_before`). The listings are the same.
- A jump that takes long to evaluate and keeps giving the same answer waits for a few
  passes. Before the analysis ends, all of them are evaluated again.
- Where a pointer leads can shrink from one pass to the next, because later passes
  know more. Once it has grown four times, it can only grow. This used to count every
  change; then an address that was unknown for just one pass could stay unknown
  (49 of them in `X`).
- What handlers change, and what they reach through pointers, can shrink as well, but only
  a few times (`use_handlers`). So can the places that returns with another stack pointer
  lead to (`find_reentries`), and whether there are any such returns (`watch_tasks`).
- What is known about a `ret` changes with the code, and the code with it. Whether there is a call
  before an address is learned once: what was walked there still counts if it is not reached any
  more (`learn_calls`). Its bytes would only give the first answer again. A scope is walked again
  for the same missing return address at most five times (`look_again_at_returns`). Where a shared
  `ret` leads only depends on the code that leads to it and on where it has led before. If that
  makes the paths too many, it keeps the places it has (`shared_returns`, `toomany`). They used to
  go, and then there were few paths again. Like every scope, it is walked 400 times at most.
- A target that is only from an earlier search is likely at most, or goes. That can change what the
  next search finds, so all targets are judged anew after every change (`review_targets`). One
  that was taken back three times is never more than likely again.
- Later searches take targets out of a list at most six times (`Jump::keep_only`). A table can
  end at code that only its own entries lead to. Then an entry behind that end comes and goes: it
  makes that code certain, and that code speaks against it. It stays, likely at most (`swing`). It used
  to stay with the mark it had last, and was called proven.
- What code in RAM is decides which stores there are, and those what the code is. A byte of
  it that has changed more than 12 times counts as not certain from then on, whatever is stored
  there (`settle_ram_code`, `RamByte::restless`, `restless`). At most the 16 numbers known by then are
  followed, as guesses. A jump whose target depends on such a byte has no complete list. The
  listing says so there and in the summary. Only changes to bytes that were used make the analysis
  go on.
- Which stores are only a guess can change with what is in RAM as well. After 12 changes
  (`guessed_changes`) the numbers from guessed code stay as they are, and the byte keeps them.
- Whether an instruction in RAM is certain can change six times, and so can whether a routine
  returns for certain. After that they stay a guess (`Jump::revised`, `unsure_changes`).
- One `ret` can run several routines in a row (`chain`), thousands of them if a list of addresses
  is used as the stack (`longchain`). They are followed one after the other in `tail_call`. A
  routine that leaves its own address on the stack comes back forever, though (`ownreturn`,
  `swapreturn`). If the stack pointer is not above where it was when the same instruction entered
  the routine before (`comes_back`), its code is walked as a part of the routine that goes
  there, and becomes an ordinary loop. That must not depend on whether the routine is known to look
  at its return address: a guess does not count for that (`guessedreturn`), and a loop can hide
  it (`runreturn`).
- Symbols that only pass on one value among themselves are replaced by that value
  (`Analyzer::Meanings`), at most three times for each scope.

This is no proof that every game comes to an end. On 28 December 2026, 119 games were tried with
nine others next to each: 107 were done within 40 minutes, 25 of them within one, and 12 were cut
off then. Five of these were run without a limit, four of them a day earlier, and all five came to an
end. `Swamp Thing` took longest: 214 passes in 111 minutes. For the other seven it is not known.

## Names of cells

`globals.cpp` decides which cells get a name. A store counts if it changes the same cell in all
copies of its code, and if `Report::leads` has no other address for it. So a routine that is
given the address by two callers does not count, and neither does a loop over several cells.

All texts are made with addresses, and `Report::with_names` puts the names into the finished
listing. It knows the forms in which an address stands for a cell: `[$C0A0]`, `[2:$C0A0]`,
`[LCDC]`, and `at $C0A0` with nothing after it. That way names cannot change where a long text is cut
off, in which order texts come, or what the JSON says, and texts that were made during the
analysis get them as well.

A number has no origin in an AST: `$C0A0` is the same tree wherever it comes from. So for `ld hl,
$C0A0` there is a search of its own (`Report::is_address`). It follows both halves of the number
along the paths, through other registers, `push` and `pop`, and into routines, until a pair of
registers that holds exactly this number is used as an address. It does not go through memory, and
not from a routine back to its callers. Then the number stays, although it may be an address.

## Where things are

| File | Rust | Contents |
|---|---|---|
| `rom`, `decode` | same | cartridge and instruction decoding |
| `expr` | same | ASTs: building, simplifying, printing |
| `pmap` | same | snapshots of memory that share structure; runs of cells are stored once |
| `disk` | | arrays that continue in a temporary file |
| `state` | same | registers and memory, and what an instruction does to them |
| `analysis` | same | lanes, scopes, routines, loops, passes |
| `eval` | same | evaluating ASTs path by path, jump tables |
| `values` | same | sets of values for the whole program: pointers, hard jumps |
| `ranges` | | such a set |
| `sat` | | a small SAT solver |
| `liveness` | | which results of routines have an effect on the rest of the program |
| `output` | same | disassembly, JSON, summary, exports, what reads depend on |
| `globals` | | names of cells in the listing |
| `hash_map`, `flat_set`, `rc` | standard library | containers |

## Keeping the output stable

ASTs are numbered in the order they are first built, and alternatives are listed
in that order. So never build two ASTs in one argument list: C++ does not say which
one is built first. Use a variable for each. `hash_map.hpp` has a fixed order of its
own, unlike `std::unordered_map`, for the same reason.
