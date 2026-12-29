// Lanes, scopes and routines.
//
// A lane walks code from some location until it returns, meets code that has
// already been walked, or cannot tell where to go next. What it walks is cut
// into scopes: straight runs that begin at an entry point, a jump target or a
// merge point. A scope's parents are the scopes control can come from.
//
// Where parents disagree about a register or memory cell, that cell becomes a
// symbol in the scope's table, and the scope and everything after it is walked
// again with the symbol in place. A cell turns into a symbol at most once per
// scope, so this settles.
//
// Each routine is walked once with symbols for its inputs. Every call then
// applies the routine's results with the caller's own values filled in.

#pragma once

#include "decode.hpp"
#include "expr.hpp"
#include "flat_set.hpp"
#include "hash_map.hpp"
#include "pmap.hpp"
#include "rc.hpp"
#include "rom.hpp"
#include "state.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace gblanes {

using FuncId = uint32_t;
using ScopeId = uint32_t;
using SiteId = uint32_t;
using LaneId = uint32_t;
using JumpId = uint32_t;
/// Index into `Analyzer::frames`; 0 means "not inside an inlined routine".
using Ctx = uint32_t;
/// Conditions known to hold: a 1-bit AST and its value.
using Conds = std::vector<std::pair<E, bool>>;
/// What has to hold for control to go somewhere, if anything.
using Cause = std::optional<std::pair<E, bool>>;
/// A block of `2^size` neighboring cells that hold the same thing.
struct Block {
    Key key = 0;
    int size = 0;
    Content content;
};
/// A location inside a certain inlined copy of the code around it.
using Place = std::pair<Ctx, Loc>;

constexpr FuncId MAIN = 0;
/// "No such scope" or "no such routine".
constexpr uint32_t NOBODY = UINT32_MAX;
/// Location of the virtual scope where a routine's returns merge.
constexpr Loc EXIT = UINT32_MAX;

struct Options {
    bool cgb = false;
    /// Instructions to execute before giving up on a loop with known values.
    size_t run_cap = 150'000;
    size_t max_passes = 1000;
    bool guess = true;
    std::vector<Loc> entries;
    /// Where computed jumps were seen to go while the program was running.
    std::map<Loc, std::set<Loc>> witnesses;
    /// Stop here and report what is known so far.
    std::optional<std::chrono::seconds> time_limit;
};

struct Kind {
    enum Tag : uint8_t { Main, Routine, Interrupt, Extra };
    Tag tag;
    /// Which interrupt.
    uint8_t n = 0;
    bool operator==(const Kind&) const = default;
};
std::string name_of(Kind k);

/// What stands behind a call, going by what the routine does with its return address.
struct Behind {
    enum What : uint8_t {
        /// Instructions: it returns there.
        Code,
        /// Addresses: it jumps to one that it reads there.
        Addresses,
        /// Anything: it takes the address, and how far it moves that depends on what is there.
        Unknown,
    };
    What what = Code;
    /// How many bytes behind the call they start.
    uint16_t distance = 0;
    /// Whether there is more than one address.
    bool several = false;
    bool operator==(const Behind&) const = default;
};

struct Func {
    Loc entry = 0;
    Kind kind{};
    State init;
    FxMap<Place, ScopeId> starts;
    /// Which scope walked each instruction.
    FxMap<Place, ScopeId> owner;
    /// Where the return address of each inlined call is. Routines that share the code around
    /// the call share its number, but each has its own name for the stack pointer.
    FxMap<Ctx, E> slots;
    std::vector<ScopeId> scopes;
    ScopeId exit = 0;
    /// Scopes to process, in control-flow order.
    std::set<std::pair<uint64_t, ScopeId>> work;
    /// Number of scopes when that order was last computed.
    size_t ordered = 0;
    /// State on return, or nothing if no return has been reached.
    std::optional<State> summary;
    /// The cells in `summary` that are the same for every caller, and the rest.
    PMap constant;
    std::vector<Block> varying;
    /// Which cells in `summary` are blurred: those at known addresses, and the keys of
    /// the others.
    PMap blurred;
    FxSet<Key> uncertain;
    /// Cells whose result depends on more than the inputs; each call site gets
    /// its own symbol for them.
    std::vector<Block> named;
    /// Calls executed outright that worked, and that did not.
    uint32_t ran = 0, ran_in_vain = 0;
    std::set<SiteId> callers;
    /// Uses its return address or jumps where its caller tells it to, so it is
    /// walked again inside each caller.
    bool inlined = false;
    /// It is, because it looks at its return address or what is there.
    bool uses_return = false;
    /// What stands behind a call of it then.
    Behind behind;
    /// In how many places it is walked inside its caller.
    uint32_t copies = 0;
    /// The instruction that made it so.
    std::optional<Loc> inline_why;
    bool ime_on = false;
    bool has_loop = false;
    /// A `ret` in it can find an address that no call has left there: see
    /// `Analyzer::return_by_hand`.
    bool returns_anywhere = false;
    /// The same where the stack pointer is not the routine's own: it was in ROM at a call.
    bool stack_in_rom = false;
    uint8_t resets = 0;
    bool retired = false;
    /// An interrupt that only guessed code enables.
    bool guess = false;
    /// How often an interrupt was taken out because nothing enables it any more.
    uint8_t withdrawn = 0;
    /// Position in callee-first order; new routines come first.
    uint32_t rank = 0;
    /// When its results or callers last changed, in walks.
    uint64_t changed_at = 0;

    // Only movable: a growing list of routines must never copy them.
    Func() = default;
    Func(Func&&) = default;
    Func& operator=(Func&&) = default;

    /// The scope at the entry point.
    ScopeId first() const { return *starts.get({0, entry}); }
};

enum class EdgeKind : uint8_t { Fall, Taken, Jump, Indirect, Call, AfterCall, Return };
const char* name_of(EdgeKind k);

struct Edge {
    ScopeId to;
    EdgeKind kind;
    /// The instruction that transfers control.
    Loc from;
    State state;
    Conds conds;
    /// The branch condition is a known constant that rules this edge out.
    bool dead;
    bool operator==(const Edge&) const = default;
};

struct End {
    enum Tag : uint8_t {
        Edges,
        NeverReturns,
        Illegal,
        NoCode,
        Restart,
        Unresolved,
        GaveUp,
        /// Returns to a value that nothing shows to be a return address. Mostly it was pushed to
        /// save a register, and the program never takes this path. But that is not certain.
        Unbalanced,
    };
    Tag tag = Edges;
    /// Where a restart goes.
    Loc to = 0;
    /// What an unbalanced return takes from the stack.
    E value = 0;
    /// Whether only some of the paths that share a return take something like that.
    bool partly = false;
};

/// What a word is that a `ret` has popped, from the most to the least certain. `Analyzer::judge`
/// decides it.
struct Arrival {
    enum Kind : uint8_t {
        /// The return address of the routine.
        Own,
        /// An address to return to: behind a call, behind the data after one, or behind the jump of
        /// a routine that pushed it by hand.
        Address,
        /// Code that sets up the stack again. The program starts over there.
        Reset,
        /// Where the program goes because it has put that there: like a computed jump.
        Computed,
        /// The routine has changed its own return address. Only its callers show where it goes.
        Replaced,
        /// Nothing shows that it is a return address. Mostly a register was saved there.
        Saved,
    };
    Kind kind;
    /// Where it leads, as far as that is known.
    std::vector<Loc> to;
};

/// A word that was popped, and the stack pointer after that.
struct Popped {
    E word, sp;
    auto operator<=>(const Popped&) const = default;
};
/// What a `ret` that several paths share has popped, and what that can stand for: `ways`. They are
/// not `complete` if there are too many paths. With `others` there is more than those, and with
/// `flags` some paths have pushed AF.
struct Returns {
    Popped popped;
    std::vector<Popped> ways;
    bool complete, others = false, flags = false;
    bool operator==(const Returns&) const = default;
};

/// Outcome of running a loop whose values are all known.
struct Fixed {
    Loc from, to;
    State state;
    Conds conds;
    uint32_t iterations;
    /// Whether it stored anything besides numbers.
    bool stored_unknown;
};

struct Loop {
    FlatSet<ScopeId> body;
    /// Instructions of the body, as of when the loop was found.
    FxSet<Loc> code;
    std::optional<State> tried;
    uint32_t runs = 0;
    std::optional<Fixed> fixed;
};

/// What many paths brought to a scope when they were last merged.
struct Merged {
    struct Way {
        ScopeId from;
        State state;
        Conds conds;
    };
    std::vector<Way> ways;
    bool dead;
    /// Which `settle` this was.
    uint64_t round;
};

struct Scope {
    FuncId func;
    Ctx ctx;
    Loc loc;
    LaneId lane;
    std::optional<State> entry;
    Conds conds;
    bool dead = false;
    /// Symbol table: what the parents disagree about. One bit for each register,
    /// and the memory cells with their symbols, ready to overlay.
    uint32_t phi_regs = 0;
    PMap phi_cells;
    std::unique_ptr<Merged> merged;
    std::vector<ScopeId> parents;
    std::vector<Edge> succ;
    std::vector<Instr> instrs;
    /// State after each call in `instrs`, by index.
    std::vector<std::pair<size_t, State>> after_call;
    /// Operands of instructions in RAM that are filled in at run time.
    std::vector<std::pair<size_t, E>> computed;
    /// It starts with an instruction in RAM that may be another one than is known.
    bool unsure = false;
    FxSet<Key> reads;
    std::vector<std::pair<Key, E>> writes;
    /// What can happen between these.
    Between between;
    /// Stores and reads through pointers: the instruction and the address.
    std::vector<std::pair<Loc, E>> wild, wild_reads;
    /// `Log::pushed`.
    std::vector<std::pair<Loc, E>> pushed;
    /// Returns from such a stack: where the address is, and whether it is what is there and not what
    /// was pushed before.
    struct Popped {
        Loc at;
        E addr;
        bool read;
    };
    std::vector<Popped> popped;
    /// Addresses that were taken to be the one they have as far as is known. That
    /// has to be checked again when more is known.
    std::vector<Settled> settled;
    std::vector<std::pair<E, E>> wild_values;
    std::vector<Registers> halts;
    std::vector<SiteId> sites;
    /// Computed jumps and calls whose bank is computed. Only the last one can
    /// leave the scope.
    std::vector<JumpId> jumps;
    /// Where it looked at its routine's return address.
    std::optional<Loc> touched;
    StackUse stack;
    /// Where it returns to at its end, if that depends on the path.
    std::optional<Returns> returns;
    End end;
    std::unique_ptr<Loop> loop;
    bool force = true;
    /// Position in control-flow order.
    uint64_t order = 0;
    uint32_t walks = 0;
    /// How often symbols were turned back into values; bounded so that this
    /// cannot go back and forth forever.
    uint8_t unstuck = 0;
    /// When what leaves it last changed, or it lost a parent, in walks.
    uint64_t changed_at = 0;
};

struct Site {
    FuncId func;
    Loc loc;
    ScopeId scope;
    /// How many calls the instruction made before this one. A jump to a routine calls it if a
    /// return address was pushed by hand, and that can lead to the next routine.
    uint32_t step = 0;
    std::vector<FuncId> callees;
    /// State on entry to the callee.
    State state;
    Conds conds;
    /// Result of executing the call outright: the state it was tried with, and
    /// the state afterwards if that worked.
    struct Run {
        State tried;
        std::optional<State> result;
        /// Whether it stored anything besides numbers.
        bool stored_unknown = false;
        /// It has to be repeated when the call is walked again. Until then, what comes after the
        /// call is what this run has left.
        bool outdated = false;
    };
    std::optional<Run> run;
    /// How often that failed.
    uint8_t failures = 0;
    uint64_t changed_at = 0;
    /// What the callee leaves behind is from its summary. That takes the stack to be in RAM.
    bool by_summary = false;
};

/// An inlined call: where control goes back to its caller.
struct Frame {
    Ctx parent;
    Loc site;
    FuncId func;
};

enum class JumpKind : uint8_t {
    Hl,
    /// A return to something other than the caller.
    Ret,
    /// A jump into `$4000-$7FFF` while the bank is unknown.
    BankedJump,
    BankedCall,
    /// A jump instruction in RAM whose operand is computed.
    Vector,
    /// No jump: an instruction in RAM that is not certain. The address is its first byte, and
    /// the targets are the instructions that can be there. See `Analyzer::versions`.
    Code,
};
const char* name_of(JumpKind k);

enum class Proof : uint8_t {
    /// Every value the address can take is a usable target.
    Proven,
    /// Read from a table whose slots all hold code addresses, but the index was
    /// not pinned down.
    Likely,
    Guess,
    /// Seen while the program was running, but not found by the analysis itself.
    Witnessed,
};
const char* name_of(Proof p);
using Targets = std::map<Loc, Proof>;

/// Values of up to three trees at once; unused ones are 0.
using Row = std::array<uint16_t, 3>;

struct Solved {
    /// Values of the requested trees, and whether they come from trying every
    /// value of an unknown that nothing limits.
    std::map<Row, bool> rows;
    /// Those that were only found by going around a loop which the jump comes after, if the search
    /// did not get to its end. What a loop leaves behind is the value of its last round, and nothing
    /// says which one that is.
    std::set<Row> rounds;
    /// Something else than what such a loop moves decides when it ends, like a counter. Then the sets
    /// of `Values` have every round of it, too, because they do not know which values belong together.
    bool any_round = false;
    /// Symbols that could not be resolved.
    std::set<E> stuck;
    bool truncated = false;
    /// There are too many paths, but every value was tried that a mask lets through.
    bool masked = false;
    /// The ways to get here that were not followed to their end, unless there are too many
    /// of them. All values are in `rows` or come from one of these.
    struct Rest {
        std::array<E, 3> slots;
        Conds conds;
        /// What it leads to belongs to `rounds`.
        bool some_round = false;
    };
    std::vector<Rest> rest;
    bool rest_lost = false;
    /// Assumes interrupts arrive while the program waits for one.
    bool assumed = false;
    /// Some values are from a store through a pointer. Which ones belong together is not known.
    bool by_pointer = false;
    /// It depends on code in RAM that kept changing (`RamByte::restless`).
    bool restless = false;
    /// Code that is only a guess also stores half of the address. What that makes was
    /// left out.
    bool half_guessed = false;
    /// One half of a word that this was read from can change without the other. What that makes
    /// was left out. Who can do it: bits of `HalfBy`.
    uint8_t half_changed = 0;
    size_t halts = 0;
    /// Constant part of the table address, if there is one.
    std::optional<uint16_t> base;
    /// All such parts, if paths lead to several tables.
    std::set<uint16_t> bases;
    /// Distance between the entries the index can select, if known.
    uint32_t stride = 0;
    /// Where the table starts that a row was read from, for rows whose slot was a known high
    /// byte with an index in the low one. 0 if ways through several tables lead to it.
    std::map<Row, uint16_t> starts;
    void read_from(uint16_t start, const Row& row) {
        const auto [from, fresh] = starts.emplace(row, start);
        if (!fresh && from->second != start) from->second = 0;
    }
};

/// Everything consulted while evaluating an AST.
struct Deps {
    FxSet<ScopeId> scopes;
    FxSet<FuncId> funcs;
    /// Cells whose stored values were used, with how many there were.
    FxMap<Key, size_t> cells;
    /// Words whose values were used, by the address of the first cell, with a number for them:
    /// see `Words::version`.
    FxMap<Key, uint64_t> words;
};

/// Where an indirect jump can go.
struct Found {
    Targets targets;
    /// Every value was tried, so targets that are absent can be withdrawn.
    bool complete;
    /// And all of them are targets.
    bool all;
    /// The same, except that nothing may limit the index.
    bool fits;
    /// Not all of them are, but only because nothing limits the index of a table. All slots that
    /// it can get to hold code, up to the end of the table.
    bool only_index;
    std::optional<std::string> problem;
};

struct Jump {
    FuncId func;
    Loc loc;
    ScopeId scope;
    JumpKind kind;
    E dest, bank;
    Conds conds;
    Targets targets;
    /// Why some targets may be missing.
    std::optional<std::string> problem;
    /// Every value the address can have was found, and all of them are targets.
    bool complete = false;
    /// A call from which no way back was followed, if other values can come from behind it: see
    /// `Analyzer::find_cut_calls`. No way on is missing for the callers that are known.
    std::optional<Loc> cut_at;
    /// Whether the list has everything, whoever comes here.
    bool has_all() const { return complete && !cut_at; }
    /// See `Found::only_index`.
    bool only_index = false;
    /// How often targets were taken out because a later search did not find them, and how often
    /// that was this target.
    uint8_t revised = 0;
    std::map<Loc, uint8_t> taken_out;
    static constexpr uint8_t MAX_REVISED = 6;
    size_t keep_only(const Targets& found);
    /// Targets that `weigh_targets` left out.
    Targets withheld;
    /// What the last searches found: the one along the paths, and the one in the sets if there
    /// was one. The better mark counts. Other targets are from earlier searches.
    Targets latest;
    /// Targets that are no guess only because of the code that stores them: see `stored_whole`.
    std::map<Loc, std::vector<ScopeId>> stored_by;
    /// Targets that are none of the values, although one of these searches tried them all.
    std::set<Loc> ruled_out;
    /// How often `review_targets` took back what an earlier search had said about a target.
    std::map<Loc, uint8_t> taken_back;
    static constexpr uint8_t MAX_TAKEN_BACK = 3;
    /// The best mark for targets that only earlier searches found, or that come and go.
    static constexpr Proof UNCONFIRMED = Proof::Likely;
    /// Whether a target comes and goes. What it leads to decides itself whether it counts then,
    /// so there is no telling.
    bool keeps_changing(Loc to) const {
        const auto often = [&](const std::map<Loc, uint8_t>& times) {
            const auto x = times.find(to);
            return x != times.end() && x->second >= MAX_TAKEN_BACK;
        };
        return often(taken_back) || (revised >= MAX_REVISED && often(taken_out));
    }
    bool is_outdated(const Targets::value_type& target) const {
        return target.second != Proof::Witnessed && !latest.contains(target.first);
    }
    /// Whether no way on is missing. A table that is taken to end where its slots stop to hold code
    /// is taken as a whole: its targets count as code that needs no guess, too.
    bool is_whole() const {
        return complete || (only_index && withheld.empty() && std::all_of(targets.begin(), targets.end(), [&](const auto& t) {
            return (t.second == Proof::Proven || t.second == Proof::Likely) && !is_outdated(t) && !keeps_changing(t.first);
        }));
    }
    /// The values it was found to take, and what that was derived from.
    struct Cached {
        E dest, bank;
        Conds conds;
        Solved result;
        Deps deps;
        uint64_t at;
    };
    std::unique_ptr<const Cached> solved;
    /// If that did not get to its end: the values from `Values::solve`, if each is a target.
    std::unique_ptr<const Solved> by_sets;
    /// Path-by-path evaluation ran out of steps before, also if a mask gave an answer then; do not
    /// spend as much on it again.
    bool hard = false;
    /// How often in a row that gave nothing new, and until which pass it can wait
    /// for the next time.
    uint8_t idle = 0;
    size_t rest_until = 0;
    /// A return with a stack pointer that was itself loaded from somewhere.
    bool switched = false;
    /// Which byte of the opcode is not certain (`JumpKind::Code`): the one after `$CB`.
    bool second = false;
    /// The bank that a new task starts with, if it is known: see `Values::planted`.
    struct Start {
        std::optional<uint16_t> bank;
        /// Later passes know more, so this can change, but not forever.
        uint8_t changes = 0;
        /// Returns whether that is new.
        bool set(std::optional<uint16_t> now) {
            if (now == bank || changes >= MAX_REVISED) return false;
            bank = ++changes < MAX_REVISED ? now : std::nullopt;
            return true;
        }
    };
    /// Where that starts new tasks.
    std::map<Loc, Start> planted;
    /// The banks that they were taken to start with because it cannot be proven.
    std::set<uint16_t> assumed_banks;
    /// What the registers hold there, if it is.
    Registers registers{};
    /// A return with a fixed stack pointer that leads into ROM.
    bool stack_in_rom = false;
};

/// A place behind a call that control comes to once more, without that call: `longjmp` loads
/// a stack pointer that was noted there, and returns. The registers are those of that return
/// then, and memory is not what it was when the call came back.
struct Reentry {
    /// The returns that lead there.
    std::vector<JumpId> from;
    /// The registers that hold the same number at all of them.
    std::array<std::optional<uint16_t>, NREG> fixed;
    bool operator==(const Reentry&) const = default;
};

enum class LaneKind : uint8_t { Start, Branch, Indirect, Routine, Interrupt };
const char* name_of(LaneKind k);

struct Lane {
    LaneKind kind;
    Loc start;
    std::optional<Loc> from;
    Cause cond;
};

/// What is stored in a byte of RAM anywhere in the program, if it is executed.
struct RamByte {
    /// All numbers, in ascending order. What only fills memory is left out: nothing jumps there
    /// then. So zero is only one of them if it is part of something that was copied.
    std::vector<uint8_t> numbers;
    /// Those that something else than a run stores there (`Analyzer::copied`).
    std::vector<uint8_t> alone;
    /// Something that is no number is stored there as well.
    bool more = false;
    /// Zero is stored there by itself. That is no instruction, but it can be an operand.
    bool zero = false;
    /// Zero is stored there through a pointer, or was left there from clearing memory when code
    /// was put together around it. That can be a place for an operand that is filled in later, so
    /// it is not certain that it stays.
    bool cleared = false;
    /// Numbers that only guessed code stores there, where certain code has stored something.
    std::vector<uint8_t> guessed;
    /// The most likely one, for telling code from data.
    std::optional<uint8_t> likely;
    /// It was something else in too many passes (`Analyzer::MAX_CODE_CHANGES`). Then it is not
    /// certain, and nothing here changes any more.
    bool restless = false;
    bool operator==(const RamByte&) const = default;
};

/// Values stored to each memory cell anywhere in the program.
using Stores = FxMap<Key, std::vector<E>>;

/// Values stored to a cell together with one to the next cell, and those that were
/// stored without one to the next cell or to the one before. What nothing can see before it
/// is stored over is in none of them.
struct Words {
    FxMap<Key, std::vector<std::pair<E, E>>> together;
    /// Those of them that are numbers, with the code that stores them, and whether that is no guess.
    struct Number {
        uint16_t value;
        ScopeId who;
        bool sure;
    };
    FxMap<Key, std::vector<Number>> numbers;
    FxMap<Key, std::vector<E>> without_next, without_previous;
    /// Values stored through pointers that can change one half of the word at a cell, and never
    /// the other one: the low half, or the high one.
    std::array<FxMap<Key, std::vector<E>>, 2> by_pointer;
    /// The same if the pointer can also hit the other half instead. Not in loops that go on to
    /// the next cell before anything else runs: they change both.
    std::array<FxMap<Key, std::vector<E>>, 2> either;
    /// The same for what interrupt handlers store, with the handlers that do so, one bit for
    /// each, and those of them that get there without a guess. Without one half it stays as it was.
    struct Stored {
        std::optional<E> low, high;
        uint8_t who;
        uint8_t surely;
        bool operator==(const Stored&) const = default;
    };
    FxMap<Key, std::vector<Stored>> by_handlers;
    /// How a word can turn out to be made of halves that were never stored together, because
    /// an interrupt comes in between. Only if that gives something that is in none of the
    /// lists above.
    struct Mixed {
        /// These handlers can find a word of which only one half has been stored.
        uint8_t seen_by = 0;
        /// A handler can store the word while only one half has been stored. The other one
        /// then stays in what the handler has left.
        bool stays = false;
        /// A handler can store the word while only one half has been read.
        bool in_reading = false;
        /// A handler stores the word through a pointer, so that it is not in `by_handlers`.
        bool unlisted = false;
        bool operator==(const Mixed&) const = default;
    };
    FxMap<Key, Mixed> mixed;
    /// All words that can stay like that, new or not.
    FxMap<Key, std::vector<std::pair<E, E>>> torn;
    /// See `Between::whole`.
    FxMap<Key, std::vector<std::pair<uint32_t, uint32_t>>> whole;
    /// Which handlers run a routine, and the cells that each of them reads.
    FxMap<FuncId, uint8_t> run_by;
    std::array<PMap, 5> read;

    /// A number that changes if anything about the word at `k` does.
    uint64_t version(Key k) const;
    mutable FxMap<Key, uint64_t> versions;
};

/// See `Solved::half_changed`.
enum HalfBy : uint8_t {
    BY_INTERRUPT = 1,
    BY_POINTER = 2,
    /// Both halves: see `Analyzer::solve_target`.
    BY_MANY_WAYS = 4,
    /// The whole word or a single cell: see `Analyzer::handler_came_before`.
    BEFORE_CALL = 8,
    /// A register or cell: see `Analyzer::find_open_ends`.
    AFTER_CALL = 16,
    /// Both halves, in code that the handler only reaches through a guess.
    BY_GUESS = 32,
};

class Analyzer {
public:
    std::shared_ptr<const Rom> rom;
    Options opt;
    /// Evaluating a tree is not a change to the analysis.
    mutable Arena ar;
    std::vector<Func> f;
    std::vector<Scope> sc;
    std::vector<Site> sites;
    std::vector<Jump> jumps;
    std::vector<Frame> frames;
    std::vector<Lane> lanes;
    FxMap<Loc, FuncId> by_entry;
    /// Those before this one were routines already when `find_tail_calls` looked last.
    FuncId routines_seen = 0;
    Volatile vol;
    /// The same by handler, for the walk along the paths.
    Handlers handlers;
    /// Registers that a handler loses only in code that is a guess, one bit for each. It is
    /// taken to restore them.
    std::array<uint32_t, 5> maybe_lost{};
    /// How often what is known about them has changed.
    uint32_t handlers_changed = 0;
    /// How often it turned out that they do not reach what is behind an address after all.
    uint32_t behind_shrunk = 0;
    /// What computed stores leave in the cells they can lead to.
    Volatile loose;
    /// How many computed stores were given up on when values were last worked out.
    size_t given_up = 0;
    /// How many cells and stacks were followed less exactly then, to save time.
    size_t less_exact = 0;
    /// In how many passes that happened. What a jump gets in one pass can stay,
    /// but as `Jump::UNCONFIRMED`.
    size_t less_exact_passes = 0;
    /// Where computed addresses lead, by scope and by address alone.
    Pointers pointers;
    Leads leads;
    /// Cells that calls and what follows them use as the stack, now and when the
    /// pointers were last looked at.
    PMap call_stack, stack_then;
    /// Cells that a task switch can change, and how often it turned out that there is none.
    PMap others_write;
    uint32_t tasks_forgotten = 0;
    /// Where control comes back to with another stack pointer, and how often that has changed.
    FxMap<Loc, Reentry> reentries;
    uint32_t reentries_changed = 0;
    /// Bytes that code copied into RAM, once known.
    std::map<uint16_t, RamByte> ram_code;
    /// Stores through pointers that could hit code in RAM, but not much is known about the
    /// address. They are taken to miss these cells.
    std::map<Loc, PMap> passed_by;
    /// What the other stores through pointers leave in cells that can hold code.
    Volatile aimed;
    /// Those bytes that something was concluded from.
    mutable FxSet<uint16_t> code_used;
    const RamByte* stored_in(uint16_t a) const {
        code_used.insert(a);
        const auto known = ram_code.find(a);
        return known == ram_code.end() ? nullptr : &known->second;
    }
    /// What is probably in a byte of RAM when it is executed.
    std::optional<uint8_t> likely_byte(uint16_t a) const {
        const auto known = ram_code.find(a);
        return known == ram_code.end() ? std::nullopt : known->second.likely;
    }
    /// How often each byte of it turned out to be another one, and only `RamByte::guessed`.
    std::map<uint16_t, uint8_t> ram_code_changes, guessed_changes;
    /// Stores in code that is only a guess: scopes that make them, and other places, which are
    /// stores through pointers, runs, and calls that hand over the value.
    struct Guessers {
        std::set<ScopeId> scopes;
        std::set<Loc> places;
        void add(const Guessers& more) {
            scopes.insert(more.scopes.begin(), more.scopes.end());
            places.insert(more.places.begin(), more.places.end());
        }
    };
    /// Those that store something else in a byte that certain code has put there. They do not
    /// make it less certain.
    std::map<uint16_t, Guessers> not_counted;
    /// What `stored_code` finds.
    struct StoredCode {
        std::map<uint16_t, RamByte> bytes;
        /// The bytes where more than zeros and what fills memory is stored.
        std::set<uint16_t> known;
        std::map<Loc, PMap> passed_by;
        Volatile aimed;
        std::map<uint16_t, Guessers> guessers;
    };
    /// When one that was used last changed, in walks.
    uint64_t code_changed_at = 0;
    /// An instruction that can be at an address in RAM where others can be as well. Code that
    /// starts with it has its number in place of a bank (`in_version`). What follows keeps the
    /// number until control comes to that address again, or leaves the RAM.
    struct Version {
        uint16_t at = 0;
        /// The opcode. After the prefix `$CB` both bytes: `$CBC7` is `set 0, a`.
        uint16_t op = 0;
        /// Its number in the listing, where only those are counted that are left in the end.
        uint16_t name = 0;
        uint8_t first() const { return static_cast<uint8_t>(op > 0xFF ? op >> 8 : op); }
        /// The last byte of the opcode, which is the one that was asked for, and where it is.
        uint8_t last() const { return static_cast<uint8_t>(op); }
        uint16_t last_at() const { return static_cast<uint16_t>(at + (op > 0xFF ? 1 : 0)); }
    };
    std::vector<Version> versions{Version{}};
    std::map<std::pair<uint16_t, uint16_t>, uint16_t> version_ids;
    /// What was found first at each place in RAM. Whatever else is there has a version of its
    /// own, even if the way there says which one it is, so that the listing can tell them apart.
    FxMap<Loc, uint16_t> first_found;
    /// How many different instructions are followed at one address.
    static constexpr size_t MAX_VERSIONS = 16;
    /// If there are more within that many bytes, not counting the first one at each address, this
    /// is no code but data that changes. The listing says so where control gets there.
    static constexpr size_t MAX_VERSIONS_AROUND = 24;
    static constexpr uint16_t AROUND = 32;
    bool is_changing_data(uint16_t at) const;
    /// What changed more often counts as not certain from then on.
    static constexpr uint8_t MAX_CODE_CHANGES = 12;
    bool is_restless(Key k) const {
        const auto known = ram_code.find(static_cast<uint16_t>(k));
        return is_the_code(k) && known != ram_code.end() && known->second.restless;
    }
    /// An instruction in a routine, and the inlined copy it is in.
    using Spot = std::pair<FuncId, Place>;
    /// Values stored while executing fixed loops.
    FxMap<Key, std::vector<uint8_t>> run_writes;
    /// What such a loop, or a call that was executed, left in cells that can hold code.
    struct RunCode {
        FxSet<std::pair<Key, uint8_t>> numbers;
        /// What is no number: a tree from before the run, the content of another cell, or
        /// anything else.
        FxSet<std::pair<Key, E>> values;
        FxSet<std::pair<Key, uint16_t>> moved;
        FxSet<Key> unknown;
        /// Where it left a zero from clearing memory next to code that it stored there afterwards.
        FxSet<Key> cleared;
        bool empty() const { return numbers.empty() && values.empty() && moved.empty() && unknown.empty() && cleared.empty(); }
        void add(const RunCode& more);
    };
    /// By the loop or the call. The same code can be certain on one way and a guess on another.
    std::map<Spot, RunCode> run_code;
    /// What each of those runs left in cells that can hold code, in order, with -1 for what is no
    /// number. A run stores all of it, so what two of them left is only mixed if one did not get
    /// to the other's cell.
    std::set<std::vector<std::pair<uint16_t, int16_t>>> copied;
    size_t copied_cells = 0;
    /// More than that are not remembered, and then all bytes count as possible next to each other.
    static constexpr size_t MAX_COPIED = size_t{1} << 23;
    /// The words in adjacent cells that such loops stored, by the address of the first cell. No
    /// more than this for each.
    static constexpr size_t MAX_RUN_WORDS = 64;
    FxMap<Key, std::vector<uint16_t>> run_words;
    /// Addresses the program stores to RAM as a whole word.
    FxSet<uint16_t> stored_words;
    /// Everything stored to cells whose bank matters, and to those a task switch can change.
    Stores in_banks, in_tasks;
    /// What `words` found at the start of this pass.
    Words neighbors;
    Words words();
    /// Two stores through pointers right after each other that make a word, by their places in
    /// `Scope::wild_values`.
    struct WildPair {
        size_t low, high;
        /// One of them is stored over at once. That is seen by nobody but a handler.
        bool over;
        /// The interrupts that can arrive in between.
        uint8_t exposed;
    };
    std::vector<WildPair> wild_pairs(ScopeId s) const;
    /// Whether an interrupt or another task can come between the two halves of a word, given the
    /// symbols for them, so that they do not belong together.
    bool can_be_mixed(const Words& words, const Node& low, const Node& high) const;
    bool left_by_open_call(const Node& n) const;
    /// Whether the two halves of a word can have been read before and after an interrupt, or
    /// before and after other tasks had their turn.
    bool read_apart(const Words& words, const Node& low, const Node& high) const;
    Words::Mixed how_mixed(const Words& words, Key k) const;
    /// The interrupts that can arrive in a part of scope `s`, going by `State::exposure`.
    uint8_t arriving(ScopeId s, std::span<const uint16_t> exposed) const;
    /// The handlers that read both halves of the word at `k`, and those that store both.
    uint8_t read_by(const Words& words, Key k) const;
    uint8_t stored_by(Key k) const;
    /// Scopes that can be reached without relying on a guess.
    FxSet<ScopeId> certain;
    /// Scopes that never run, as far as the code was found: every way there comes from code
    /// that is certain, and contradicts itself. `Scope::dead` is not enough for that. What
    /// guessed code leads to can be real code whose callers were not found.
    FxSet<ScopeId> never_run;
    /// The same, and those of which only the first instruction is a guess, not the way there.
    FxSet<ScopeId> certain_ways;
    /// What is certain as long as nothing but numbers is stored in code in RAM: see `find_real`.
    FxSet<ScopeId> real;
    /// Routines that only return if instructions in RAM are what they are taken to be.
    FxSet<FuncId> unsure_returns;
    FxMap<FuncId, uint8_t> unsure_changes;
    /// Routines in which it is not known everywhere where control goes, and the first such place.
    /// They can return with something else than what was found.
    std::map<FuncId, Loc> open_ends;
    FxMap<FuncId, uint8_t> open_changes;
    /// Where they are called, and the cells that they change.
    FxSet<Loc> open_calls;
    PMap open_cells;
    /// How little each scope can be relied on, and the best of that for each place
    /// in ROM where a scope starts.
    FxMap<ScopeId, uint32_t> doubt;
    FxMap<Loc, uint32_t> start_doubt;
    /// Where the longest of the scopes that start there ends.
    FxMap<Loc, Loc> start_end;
    std::optional<uint8_t> wram_bank = uint8_t{1};
    uint64_t walks = 0;
    /// How often `settle` was called.
    uint64_t rounds = 0;
    /// Why the analysis ended before everything was settled, if it did.
    std::optional<std::string> stopped;
    size_t passes = 0;
    /// Calls and other stores on a stack that is not in RAM, at least not all of it or not always,
    /// although what is said about them takes it to be there.
    std::vector<Loc> stack_lost;
    /// Where the stack depends on the way there, and one of the places is not in RAM: stores, and
    /// returns that would find something else then.
    std::set<Loc> doubtful_pushes;
    std::set<std::pair<ScopeId, Loc>> doubtful_returns;
    /// The state that a scope starts with, with a number for the stack pointer if `stack_of` has one.
    State start_of(ScopeId s);

    Analyzer(Rom image, Options options);

    /// Analyze until nothing new turns up. `progress` is called after each pass.
    void run_passes(const std::function<void(const Analyzer&)>& progress = {});

    Origin origin(FuncId id) const;
    /// The value of a register or cell, evaluated.
    E value(FuncId id, const State& st, Key k) { return ar.eval(st.get(ar, origin(id), opt.cgb, leads, k)); }
    /// What a register or cell holds when a call hands it over. Stores through pointers
    /// can have changed a cell since the caller put something there.
    E handed_over(const Site& s, Key k);
    /// Whether a handler can have changed a cell between that and the call. If interrupts are
    /// off at the call, `handed_over` does not say so.
    bool handler_came_before(const Site& s, Key k);
    std::vector<ScopeId> live_scopes() const;
    std::vector<JumpId> live_jumps() const;
    bool in_filler(Loc at) const;
    /// What is at $38 is no routine, so `rst $38` is never code.
    bool nothing_at_38 = false;
    /// Whether a scope is where its routine starts, so that control can also
    /// come from the routine's callers.
    bool at_entry(const Scope& s) const { return s.ctx == 0 && s.loc == f[s.func].entry; }
    /// Edges that lead to a scope, without those that are ruled out unless all
    /// of them are.
    std::vector<const Edge*> arrivals(ScopeId s) const;
    bool is_older(const Node& n, ScopeId s);
    /// Natural loops of a routine: header and body. An edge back to a scope on
    /// the walker's own path is what makes a loop.
    std::map<ScopeId, FlatSet<ScopeId>> find_loops(FuncId id) const;
    /// How to say what depends on more than the inputs of a routine: with a symbol named
    /// after the call, with the routine's own symbols, or with those in a frame of their own.
    enum class Results : uint8_t { Named, Own, Apart };
    /// The frame of the callee's symbols then.
    static constexpr uint32_t CALLEE = 1;
    /// State after routine `g` returns to a call site, in terms of the caller's
    /// values and `g`'s own symbols.
    std::optional<State> outcome(SiteId site, FuncId g, Results how = Results::Own);
    std::optional<uint16_t> scan(SiteId site, FuncId g, Key hi);
    /// Whether two values of `SVBK` select the same bank.
    bool same_bank(E a, E b) const;
    bool rescan();
    bool find_tail_calls();
    bool watch_tasks();
    bool find_reentries(const std::vector<JumpId>& switches);
    /// Like `outcome` with `Apart`, but only for the registers in `keys`. `conds`, which are
    /// about the end of the routine, are put in the same terms.
    std::optional<State> registers_after(SiteId site, FuncId g, const std::vector<Key>& keys, Conds& conds);
    /// Registers wherever the program waits for an interrupt.
    std::vector<std::pair<FuncId, Registers>> waiting() const;
    Env env(FuncId id, ScopeId scope, Loc at, Log& log);
    /// The cell at a RAM address, whichever bank is selected.
    Key plain_cell(uint16_t a) const {
        a = rom->first_address(a);
        return leads.banks.any(mem_key(opt.cgb && a >= 0xD000 && a < 0xE000, a));
    }
    /// Everything that is listed for cell `k`. What pointers store has no bank, and neither has
    /// what is stored while it is not known which one is selected.
    template <class T>
    std::vector<T> in_any_bank(const FxMap<Key, std::vector<T>>& map, Key k) const {
        std::vector<T> out;
        for (const Key x : leads.banks.alike(k)) {
            if (const auto* list = map.get(x)) out.insert(out.end(), list->begin(), list->end());
        }
        return out;
    }
    /// Whether the cell behind this one is the same at all addresses that it has. Only then are the
    /// two halves of a word there. Behind `$DDFF` there is RAM, but not behind `$FDFF`, and `$C000`
    /// is behind `$BFFF` as well as `$DFFF`. Two cells that keep half a byte are no word either.
    bool can_be_word(Key k) const {
        const uint16_t a = static_cast<uint16_t>(k);
        return !rom->keeps_half(a) && a != 0xBFFF && a != 0xDDFF && plain_cell(static_cast<uint16_t>(a + 1)) == plain_cell(a) + 1;
    }
    /// The cell at a RAM address with the bank that is selected in `st`.
    Key cell_in(const State& st, uint16_t a) const {
        if (!leads.banks.switched(rom->first_address(a))) return plain_cell(a);
        return st.key_of(ar, leads, opt.cgb, wram_bank, a, [&](Key k) {
            const auto c = st.is_blurred(leads, k) ? std::nullopt : st.mem.get(k);
            return c ? tree_of(ar, k, *c) : ar.sym(Op::Init, k, 0, 0);
        });
    }
    /// What a cell can hold besides what is known about it: what handlers and pointers store
    /// there. `when` says when it was looked at.
    std::vector<E> also_stored(Key k, uint32_t when) const;
    std::vector<JumpId> switches_at(Loc at) const;

    // ----- Working out which numbers an AST can stand for (eval.cpp) -----

    /// The table address of the outermost memory read in a tree.
    std::optional<E> table_read(E e) const;
    std::optional<E> table_load(E root) const;
    /// Where a table starts, if its address is a constant plus an index.
    std::optional<uint16_t> table_base(E addr) const;
    uint16_t table_in_page(E addr) const;
    uint32_t table_stride(E addr) const;

    // ----- Text (output.cpp) -----

    std::string key_name(Key k) const;
    /// The name of a symbol whose cell is called `key`.
    std::string symbol_name(const Node& n, const std::string& key, FuncId within) const;
    /// Text for an AST, and its value if that is known. Inputs of routine `within`
    /// are shown without its name.
    std::string show(E e, FuncId within = NOBODY) const;
    std::string routine_name(FuncId id) const;
    std::string ram_name(Loc l) const;
    bool all_returns_known(const Returns& x, FuncId func) const;

    /// Whether to stop now: the time limit has passed or the disk is nearly full.
    bool out_of_time();

    /// Below this, only the addresses in instructions count: a computed one is hardly ever meant.
    static constexpr uint16_t FIRST_COMPUTED = 0x61;
    bool plausible(Loc at, bool computed = true);
    std::optional<uint16_t> known_bank(ScopeId s);
    std::optional<uint8_t> byte_near(Loc at, uint16_t k) const;
    bool leads_nowhere_bad(Loc at) const;
    bool holds_addresses(Loc at, bool several, int depth) const;
    Behind behind_call(Loc to) const;
    bool takes_return_address(Loc entry, int depth = 0) const;
    bool starts_well(Loc at, int depth = 0) const;
    bool reads_well(Loc at, int depth = 0) const;

private:
    /// A state control can arrive with. Only valid while no edge changes.
    struct Incoming {
        ScopeId from;
        const State* state;
        const Conds* conds;
    };
    struct Walk;
    struct Stop;
    struct Ran;
    struct Past {
        Loc to;
        State state;
        /// Whether the return address of the call is gone from the stack.
        bool returned;
    };
    /// Where control goes when a called routine returns: right after the call,
    /// or to an address that is on the stack already.
    struct Back {
        std::optional<Loc> next;
        E to = 0;
    };
    /// One instruction can make several calls and jumps, one after the other. The number says
    /// which one it is.
    FxMap<std::pair<Spot, uint32_t>, SiteId> site_ids;
    FxMap<std::pair<Spot, uint32_t>, JumpId> jump_ids;
    /// What is known about the values stored to IE.
    std::map<E, std::unique_ptr<const Jump::Cached>> known_bits;
    /// Stores in `IE` of a value that `solve` did not work out, and whether certain code does it.
    std::vector<std::tuple<ScopeId, E, bool>> hard_enables;
    /// What these can enable, and what stores through pointers can: see `find_enabled`. In `sure`, only what
    /// certain code does.
    struct Enabled {
        uint8_t all = 0, sure = 0;
        bool operator==(const Enabled&) const = default;
    } enabled_by_sets;
    uint32_t enabled_changed = 0;
    /// Whether `find_enabled` has run. Until then, stores that are not worked out can enable everything.
    bool enables_followed = false;
    /// What the other stores in `IE` can enable, those that are easy.
    uint8_t enabled_by_paths = 0;
    /// The copies of each computed jump.
    FxMap<Loc, std::vector<JumpId>> copies;
    FxMap<Place, Ctx> frame_ids;
    /// Routines with work to do, callees before their callers.
    std::set<std::pair<uint32_t, FuncId>> queue;
    /// Number of routines when that order was last computed.
    size_t ranked = 0;
    /// Scopes that were just split and have to be walked again at once.
    std::vector<ScopeId> redo;
    /// Results of calls with nothing hidden behind `Out`, by site and callee,
    /// with when they were computed.
    FxMap<std::pair<SiteId, FuncId>, std::pair<uint64_t, State>> outcomes, outcomes_apart;
    /// Symbols for a callee's results at a site, ready to overlay.
    FxMap<std::pair<SiteId, FuncId>, std::pair<uint64_t, PMap>> named_cells;
    /// Where scans through data ended, for BC, DE and HL.
    FxMap<std::pair<SiteId, FuncId>, std::array<std::optional<uint16_t>, 3>> scans;
    /// Goes to `Scope::settled` of the scope that is being walked: addresses in the
    /// results of its calls.
    std::vector<Settled> settled_by_calls;
    /// How often the end of a scan changed, and where it did so too often.
    FxMap<std::pair<SiteId, FuncId>, int> rescans;
    FxSet<std::pair<SiteId, FuncId>> unsteady;
    /// Where the program starts, after the jump at `$0100`.
    std::optional<Loc> program_start;
    /// Locations found to set up the stack, or not to.
    FxMap<Loc, bool> stack_setups;
    FxMap<Spot, std::pair<State, std::optional<Past>>> ran_past;
    /// Calls that are walked inside the caller because of where its stack is.
    FxSet<std::pair<Spot, FuncId>> stack_matters;
    /// Computed targets that turned out not to be code.
    FxSet<Loc> rejected;
    /// Whether hard jumps were left as they are although something they depend on is
    /// new, and whether that is not allowed now.
    bool rested = false, no_rest = false;
    /// When `simplify` last ran, in walks.
    uint64_t simplified_at = 0;
    /// How often they may still be tried again.
    int chances = 2;
    FxMap<Loc, bool> looks_like_code;
    /// The places right behind an instruction that was walked in an earlier pass, and whether that
    /// is a call. In one pass all answers are the same.
    FxMap<Loc, bool> calls_before;
    /// The scopes that have asked about a place.
    FxMap<Loc, FlatSet<ScopeId>> asked_calls;
    /// Where returns would lead that are taken for paths the program never takes: the scopes that
    /// end with one, and how often they were looked at again.
    struct Odd {
        FlatSet<ScopeId> scopes;
        uint32_t changes = 0;
    };
    FxMap<Loc, Odd> odd_returns;
    /// Whether certain code calls a routine at `$0038`.
    bool calls_38 = false;
    /// Where the table of a jump starts, or the first slot known to be used. A
    /// guess never reads past the start of the next table.
    struct TableStart {
        Loc at;
        bool certain;
    };
    std::map<JumpId, TableStart> tables;
    /// Memory at each read through a pointer, by the name of the reading and by scope.
    struct Seen {
        ScopeId scope;
        PMap mem, blurred;
    };
    FxMap<uint32_t, std::vector<Seen>> memory_at;
    /// How often a pointer has turned out to lead elsewhere.
    FxMap<std::pair<ScopeId, E>, uint8_t> moved;
    /// Where the stack pointer can be at the start of a scope, if it is a symbol that stands for
    /// what comes from several ways, and how often that has changed.
    struct Stack {
        E sp;
        Ranges reach;
        uint8_t times = 0;
    };
    FxMap<ScopeId, Stack> stacks;
    /// Whether reads through pointers are looked up in the scope that does them,
    /// rather than among everything that is ever stored.
    bool in_scope = true;
    /// For `Solved::any_round`.
    bool saw_counter = false;
    /// Whether the solver takes a byte that was checked for anything that passes the check,
    /// and whether it has seen such a check.
    bool by_checks = false, saw_checks = false;
    /// Whether it follows the words that a handler stores on different ways through it, and
    /// whether it has come across any.
    bool follow_ways = false, saw_ways = false;
    /// Something that has to be true for the values that the solver is asked for, like a
    /// condition, but it is followed back as well: what else is in RAM where a version of the
    /// code starts. What is stored there together stays together.
    std::optional<E> assumption;
    /// The code in RAM that the solver is asked about, from the start of its version to the last
    /// byte of the instruction. What a copy loop stores there counts as the numbers that it was
    /// found to store, not as anything that its pointers can reach, and stores that are taken to
    /// miss the code do not count (`passed_by`).
    std::optional<std::pair<uint16_t, uint16_t>> about_code;
    /// It is about which instruction is there, and some are known. If something else can be stored
    /// there through a pointer as well, there is no need to find out what (`find_versions`).
    bool numbers_will_do = false;
    bool is_the_code(Key k) const {
        const uint16_t a = static_cast<uint16_t>(k);
        return about_code && is_mem(k) && a >= about_code->first && a <= about_code->second;
    }
    bool only_numbers(Key k) const;
    bool counts_in(Key k, E e) const;
    bool only_guessed(const Jump& j, Loc to) const;
    std::optional<Loc> put_there(const Jump& j);
    bool leads_there_first(const Jump& j, uint16_t to) const;
    const Volatile& stored_by_pointer(Key k) const { return is_the_code(k) ? aimed : loose; }
    std::vector<E> by_pointer_in(Key k) const;
    std::optional<E> given_version(const Conds& conds);
    /// Whether it takes a byte for anything if a mask leaves few values of it.
    bool by_masks = false;
    /// When it was last looked whether the drive has room.
    uint64_t checked_drive = UINT64_MAX;
    Deps deps;
    /// What the search came across so far: see `Solved`.
    bool assumed = false, saw_pointer = false, saw_restless = false;
    uint8_t half_changed = 0;
    static constexpr size_t MAX_STEPS = 1500;
    size_t max_steps = MAX_STEPS;
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();

    // Tables
    FuncId add_func(Loc entry, Kind kind, State init);
    FuncId func_at(Loc entry, std::optional<Loc> from);
    ScopeId add_scope(FuncId func, Ctx ctx, Loc at, LaneId lane);
    void enqueue(ScopeId s);
    void rewalk(ScopeId s);

    // Main loop
    void rank_routines();
    void settle();
    void sort_scopes(FuncId id);
    void process(ScopeId s);
    void unwalk(ScopeId s);
    void drop_site(SiteId site, ScopeId owner);

    // Merging
    void lose(State& st, Key k) const;
    void note_pointers(Walk& w, const PMap& before, const PMap& after) const;
    std::optional<Content> agree(FuncId func, ScopeId s, Key k, int size, PMap::Maybe x, PMap::Maybe y);
    PMap merge_cells(ScopeId s, std::vector<PMap> maps, std::vector<Block>& differ, std::vector<Key>& lost);
    std::optional<E> merge_register(ScopeId s, const std::vector<Incoming>& states, Key r);
    std::pair<State, Conds> merge(ScopeId s, const std::vector<Incoming>& states, bool remember);
    bool merge_parents(ScopeId s);
    bool merged_before(ScopeId s, const std::vector<Incoming>& edges, bool dead);

    // Walking
    bool can_hold_code(unsigned a) const;
    std::optional<uint8_t> code_byte(const State& st, Loc at, uint16_t n, Trace* trace = nullptr) const;
    std::optional<Instr> fetch(const State& st, Loc at, Trace* trace = nullptr);
    std::optional<Loc> land(Loc at, const State& st, uint16_t addr) const;
    bool walk(ScopeId sid);
    bool walk_patched(Walk& w, State& st);
    std::optional<uint8_t> opcode(Walk& w, State& st, bool second = false);
    JumpId note_jump(Walk& w, JumpKind kind, bool second = false);
    bool starts_unsure(ScopeId s) const;
    bool returns_unsurely(const std::vector<SiteId>& calls, Loc at) const;
    bool find_unsure_returns();
    std::optional<Loc> open_end(ScopeId s, const std::map<FuncId, Loc>& open) const;
    bool find_open_ends();
    void doubt_results(const Walk& w, SiteId site, const std::vector<FuncId>& callees, State& after);
    void name_versions();
    bool is_patched_jump(const Instr& i) const;
    void note_patched(Walk& w, const State& st, const Instr& i);
    bool is_other_version(Walk& w, State& st, uint16_t op);
    std::optional<Loc> version(uint16_t at, uint16_t op);
    bool goes_with(const Version& version, uint16_t at, uint8_t byte) const;
    bool step(Walk& w, State& st, const Instr& i);
    ScopeId scope_at(Walk& w, Ctx ctx, Loc at, EdgeKind kind, Cause cond);
    void edge(Walk& w, Ctx ctx, Loc to, EdgeKind kind, State st, Cause cond);
    std::pair<bool, Conds> under(const Walk& w, Cause cond) const;
    void read_again(Walk& w) const;
    void enter_again(State& st, FuncId func, Ctx ctx, Loc at) const;
    Ctx leave_frames(const Walk& w, const State& st) const;
    std::optional<Loc> in_place_of_return(const Walk& w, const State& st, E v);
    bool in_own_place(const Walk& w, const State& st, E v);
    bool is_ours(FuncId func, Ctx ctx, Loc to) const;
    void jump(Walk& w, State st, uint16_t addr, EdgeKind kind, Cause cond);
    void go(Walk& w, State st, Loc to, EdgeKind kind, Cause cond);
    void start_over(Walk& w, const State& st, const std::vector<Loc>& to, Cause cond);
    bool sets_stack(Loc to);
    /// Whether this is the program from its start, also after a soft reset. It has no caller
    /// that could have left an address on the stack.
    bool is_start(FuncId id) const { return id == MAIN || f[id].entry == program_start; }
    std::optional<E> return_address(const Walk& w, const State& st);
    void tail_call(Walk& w, const State& st, const std::vector<Loc>& to, E back, Cause cond);
    bool comes_back(const Walk& w, const State& st, Loc to) const;
    void return_by_hand(FuncId id, bool Func::*how);
    void arrive(Walk& w, State st, E v, Cause cond, bool trusted);
    Arrival judge(const Walk& w, const State& st, E v, bool trusted);
    bool follow(Walk& w, const State& st, const Arrival& x, Cause cond);
    /// What came of following each path to a shared `ret`: whether one led somewhere, whether
    /// it is not known what another has popped, whether that or a saved register was popped, and
    /// whether all of them are known.
    struct Paths {
        bool found = false, others = false, odd = false, all = true;
    };
    Paths follow_paths(Walk& w, const State& st, E v, Cause cond);
    Returns popped_words(E v, E sp, std::span<const Edge> own) const;
    Returns shared_returns(ScopeId s, E v, E sp, std::span<const Edge> own) const;
    bool is_depth_known(const Popped& x, E sp, FuncId func) const;
    std::set<Loc> after_own_calls(const Walk& w, uint16_t a) const;
    std::optional<uint8_t> byte_before(Loc at, uint16_t back) const;
    bool follows_call(Loc at) const;
    bool follows_call(const Walk& w, Loc at);
    bool learn_calls();
    bool starts_code(FuncId func, Ctx ctx, Loc at);
    bool look_again_at_returns();
    bool follows_call_of(Loc at, Loc routine) const;
    bool follows_dispatch(FuncId func, Ctx within, Loc at) const;
    bool is_routine(const Walk& w, Loc to) const;
    bool by_hand(const Walk& w, const State& st, E back);
    void ret(Walk& w, State st, Cause cond);
    void note_stack(const State& st);
    std::optional<State> call_to(Walk& w, State st, E dest, Loc next, Cause cond, JumpKind kind = JumpKind::BankedCall);
    std::optional<State> call(Walk& w, State st, uint16_t addr, Loc next, Cause cond);
    std::optional<State> enter_call(Walk& w, const State& st, const std::vector<Loc>& to, Loc next, Cause cond);
    std::optional<E> lost_address(const State& st) const;
    /// Whether a word that is pushed at `a` is still there when it is popped again.
    bool keeps_word(uint16_t a) const {
        return can_hold_stack(*rom, a, opt.cgb) && can_hold_stack(*rom, static_cast<uint16_t>(a + 1), opt.cgb);
    }
    std::vector<Loc> indirect(Walk& w, const State& st, E dest, JumpKind kind, Cause cond);
    void transfer(Walk& w, const State& st, E dest, JumpKind kind, Cause cond);

    // Calls
    bool can_inline(Ctx ctx, FuncId g) const;
    void set_inline(FuncId id, Loc why);
    void wake_callers(FuncId id);
    std::optional<State> enter(Walk& w, const State& st, const std::vector<Loc>& to, Back back, Cause cond);
    std::optional<Past> run_past(const Walk& w, const State& st, FuncId g);
    SiteId link_site(Walk& w, const State& st, const std::vector<FuncId>& callees, Cause cond);
    std::optional<State> apply(SiteId site, const std::vector<FuncId>& callees);
    std::optional<State> apply_one(SiteId site, FuncId g, Results how);
    E fill_apart(SiteId site, FuncId g, E v, FxMap<E, E>& memo);
    E fill(std::optional<SiteId> namer, SiteId site, FuncId g, Key k, E v, FxMap<E, E>& memo);
    void publish(FuncId id);

    // Loops
    bool accelerate(FuncId id);
    void reset(FuncId id);
    void try_fixed_loop(ScopeId h, const std::vector<Incoming>& edges);
    void use_fixed_loops(Walk& w);

    // Execution
    /// A loop or call that was executed, and what came of it.
    struct Memo {
        Registers r;
        Trace trace;
        /// Cells at symbolic addresses at the start, if there were any that are
        /// not on the stack, and which of them were blurred.
        std::optional<std::pair<PMap, PMap>> behind_pointers;
        /// Where it ended, or nothing if it could not be executed to the end.
        std::optional<Loc> from, to;
        uint32_t iterations = 0;
        bool stored_unknown = false;
        /// What it left in cells that can hold code, and for which loops or calls that was noted.
        std::shared_ptr<const RunCode> code;
        std::vector<Spot> noted;
        Registers result;
        PMap stored, erased, blurred;
        /// What it read that is in the result, with names that say nothing yet about
        /// where the run was. See `name_readings`.
        std::vector<E> readings;
    };
    struct Task {
        FuncId func;
        Loc at;
        uint64_t code;
        E returns;
        bool operator==(const Task&) const = default;
        friend void hash_into(Fx& fx, const Task& t) {
            fx.add(t.func);
            fx.add(t.at);
            fx.add(t.code);
            fx.add(t.returns);
        }
    };
    FxMap<Task, std::vector<Memo>> done_before;
    /// The loops and calls that were executed, by where they are and whether it is a loop.
    FxMap<std::pair<Spot, uint32_t>, uint32_t> run_ids;
    /// The numbers of readings that would have the same name otherwise: by that name, and
    /// by the run and the turn in it. The first map says how many there are.
    FxMap<Node, uint32_t> same_name;
    FxMap<std::pair<Node, std::pair<uint32_t, uint32_t>>, uint32_t> reading_numbers;
    std::optional<std::pair<PMap, PMap>> behind_pointers(const State& st) const;
    bool applies(const Memo& m, const State& st, const std::optional<std::pair<PMap, PMap>>& pointers_now) const;
    std::optional<State> run_call(SiteId site, const std::vector<FuncId>& callees, Back back);
    std::optional<Ran> run(FuncId id, const State& st, Loc at, const Stop& stop, const Spot& where, bool loop);
    bool same_every_round(const State& st, Loc from, Loc to);
    std::vector<E> readings_in(const std::vector<E>& roots, bool running) const;
    E renamed(E e, FxMap<E, E>& names);
    template <class F>
    void rename(const std::vector<E>& readings, FxMap<E, E>& names, F when);
    void name_readings(State& st, const PMap& stored, const std::vector<E>& readings, const Spot& where, bool loop);
    std::optional<Ran> run_from(FuncId id, State st, Loc at, const Stop& stop, Log& log, Trace& trace, int depth = 0);
    /// How much had been read and stored when control came somewhere.
    struct Visit {
        uint32_t readings;
        size_t stores;
    };
    bool one_more_is_the_same(FuncId id, const State& st, Loc from, Loc to, const Visit& last, Trace& trace, int depth);
    bool note_run(const Log& log, RunCode& code);
    bool can_be_together(uint16_t a, uint8_t x, uint16_t b, uint8_t y) const;

    // Between passes
    void sweep();
    FxSet<ScopeId> executed_in_full() const;
    std::optional<std::vector<uint8_t>> handed_numbers(E e, std::vector<SiteId>* guessed = nullptr) const;
    FxSet<ScopeId> find_real() const;
    StoredCode stored_code(const StoredCode* sure, const FxSet<ScopeId>& counted) const;
    std::map<uint16_t, RamByte> collect_ram_code();
    void settle_ram_code(std::map<uint16_t, RamByte>& code, const Volatile& aimed_before);
    bool add_interrupts();
    bool loses(FuncId id, Key r) const;
    bool meets_interrupts(const Scope& s) const;
    bool use_handlers(Handlers now);
    bool find_wram_bank();
    void find_certain();
    void find_never_run();
    bool inline_stack_tricks();
    Behind find_behind(FuncId id) const;
    std::vector<std::pair<SiteId, FuncId>> calls_off_ram() const;
    bool follow_stacks_off_ram();
    bool find_shared_returns();
    bool runs_into_handler() const;
    bool find_routine_at_38();
    static constexpr uint32_t GUESS = 0x10000;
    FxMap<ScopeId, uint32_t> doubts() const;
    /// What `by_doubt` finds.
    struct Weighed {
        /// The doubt about the start of a scope, and about its end.
        FxMap<ScopeId, uint32_t> start, end;
        /// `Likely` targets of jumps that point into code with less doubt.
        std::set<std::pair<JumpId, Loc>> wrong;
    };
    Weighed by_doubt(std::optional<Loc> without = std::nullopt) const;
    bool code_without(Loc from, Loc to, JumpId id) const;
    std::vector<ScopeId> out_of_step(const std::vector<ScopeId>& live) const;
    FxSet<ScopeId> reached_directly() const;
    std::optional<uint32_t> code_starts(Loc from, Loc to, JumpId seen_by) const;
    bool routine_before(Loc from, Loc at, JumpId seen_by) const;
    bool reject_bad_targets();
    bool weigh_targets();
    /// How often the targets of a jump were left out. They came back in between.
    std::map<std::pair<Loc, Loc>, uint8_t> left_out;
    static constexpr uint8_t MAX_LEFT_OUT = 3;
    bool stays(Loc jump, Loc target) const;
    static void keep_out(Jump& j, Found& found);
    void say_withheld(Jump& j) const;
    void forget_runs();
    void rewalk_readers(const FxSet<Key>& cells);
    void rewalk_before(Loc at);
    const Jump* jump_at(ScopeId s, Loc at) const;
    Proof proof_of(ScopeId s, Loc from, Loc to) const;
    bool guessed(ScopeId s, Loc from, Loc to) const { return proof_of(s, from, to) == Proof::Guess; }
    bool find_pointers(class Values& v);
    bool find_enabled(Values& v);
    bool withdraw_handlers(uint8_t enabled);
    bool find_stacks(class Values& v);
    std::optional<E> loose_stack(E sp) const;
    std::optional<uint16_t> stack_of(ScopeId s) const;
    void doubt_stacks();
    std::vector<ScopeId> find_cut_calls() const;
    bool has_every_value(const Jump& j) const;
    void doubt_callers();
    bool follow_pointers();
    void note_search(Jump& j, const Found& found, const Solved& s) const;
    bool review_targets();
    struct Meanings;
    E value_of(FuncId func, Key k, Content c);
    bool simplify();
    bool still_valid(const Jump::Cached& c, const Stores& stores) const;
    void keep_stored_together(JumpId id, Solved& solved) const;
    bool resolve_jumps();

    // Evaluation (eval.cpp)
    struct Alternative;
    Stores stores();
    std::optional<E> other_half(const Alternative& from, E sym) const;
    std::optional<std::vector<std::pair<E, E>>> both_halves(E sym, E other, const Stores& stores, uint32_t then);
    FxMap<ScopeId, uint8_t> run_by_handlers(bool guess = true) const;
    /// The second half of a word, or one that is stored over, where interrupts can arrive.
    struct Half {
        /// The word when it is stored, without a half that is from before.
        std::optional<E> low, high;
        bool low_is_new;
        /// The interrupts that can arrive between the other half and this one, if that is known,
        /// and those that can arrive before the next store to the word.
        uint8_t before, after;
        /// Whether anything else than a handler can see it.
        bool visible;
    };
    void find_mixed(Words& out, const FxMap<Key, std::vector<Half>>& halves) const;
    /// Whether another task can store to the word at `k`, or to half of it.
    bool in_a_task(Key k) const;
    size_t uses_of(Key k, const Stores& stores) const;
    void used_cell(Key k, const Stores& stores);
    std::vector<E> seen_at(uint32_t when, uint16_t addr, FuncId func);
    template <class F, class G>
    Alternative rebuild(const Alternative& from, const F& replace, const G& frame);
    void number_frames(Alternative& alt, Conds& conds);
    void fill_inputs(Alternative& alt);
    /// For each scope of a routine, the last one that every way there leads through.
    struct Shape {
        uint64_t walks = 0;
        FxMap<ScopeId, ScopeId> before;
    };
    FxMap<FuncId, Shape> shapes;
    const Shape& shape_of(FuncId id);
    bool comes_first(ScopeId first, ScopeId s);
    std::vector<E> counted_by(const Alternative& alt, ScopeId loop, uint32_t frame);
    bool tests_itself(ScopeId loop, const std::vector<E>& counted) const;
    std::optional<std::vector<Alternative>> expand(const Alternative& from, E sym, const Stores& stores);
    std::array<uint64_t, 4> rank(const Alternative& alt, E sym) const;
    Solved solve(const std::vector<E>& roots, const Conds& conds, const Stores& stores, bool table, ScopeId seen_from);
    std::optional<size_t> rows_of_a_byte(std::span<const E> trees) const;
    std::vector<uint16_t> telling_values(E sym, const std::vector<E>& trees) const;
    bool try_all(const Alternative& alt, const std::vector<E>& syms, Solved& out, std::vector<Row>& rows);
    void add_witnessed(Jump& j) const;
    std::optional<Solved> finish(class Values& v, JumpId id);
    std::optional<uint16_t> possible_bits(E e, const Stores& all);
    bool starts_table(Loc at) const;
    bool high_first(E dest, const Solved& s, std::optional<uint16_t> table_bank) const;
    uint16_t entry(Loc at, bool high_first) const;
    Loc table_end(Loc start, bool high_first, JumpId id, bool own_bank = true, bool first_seen = false);
    using Table = std::map<Loc, std::vector<std::pair<Loc, bool>>>;
    std::set<Loc> row_of_jumps(const Targets& to) const;
    bool fill_gaps(Table& table, const Solved& s, const std::function<Loc(const Row&)>& slot, uint32_t stride, bool high_first);
    Loc wide_table_end(Loc start, uint32_t stride, bool high_first, const Table& table, JumpId id);
    void copy_targets(JumpId id);
    bool checks_a_byte(const Conds& conds) const;
    Solved solve_target(E dest, E bank, const Conds& conds, const Stores& stores, bool hard, ScopeId seen_from);
    Solved search_target(E dest, E bank, const Conds& conds, const Stores& stores, bool hard, ScopeId seen_from);
    bool overlap(const Targets& targets) const;
    std::vector<E> first_uses(std::span<const E> trees, E sym) const;
    std::optional<std::vector<Row>> rows_of_checks(std::span<const E> trees, const Conds& conds, bool checked,
                                                   bool any = false) const;
    std::optional<std::vector<Row>> limited_values(E dest, E bank, const Conds& conds, bool checked) const;
    bool is_shared_word(E e) const;
    std::vector<uint16_t> selected_banks(E bank, bool callers = false, bool before_calls = false, bool* all = nullptr);
    std::vector<uint16_t> banks_before_calls(JumpId id);
    std::set<Loc> given_targets(JumpId id);
    std::optional<uint16_t> bank_along(const Jump& j, ScopeId s);
    std::map<uint16_t, std::set<uint16_t>> banks_of_others(const Jump& j, const std::set<uint16_t>& own);
    std::map<Loc, std::vector<ScopeId>> stored_whole(const Jump& j, const std::set<Loc>& found);
    size_t drop_half_cleared(Targets& out, const std::set<Loc>& nonsense) const;
    Found find_targets(JumpId id, const Solved& s, std::optional<uint16_t> one_bank = std::nullopt);
    bool is_certain_way(JumpId id) const;
    Found find_versions(JumpId id, const Solved& s);
};

}  // namespace gblanes
