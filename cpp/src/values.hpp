// Whole-program value sets.
//
// `Analyzer::solve` follows paths and keeps related values together, which is
// precise but can run out of steps. This trades that for speed: every symbol gets
// the set of all values it can have, memory cells collect everything ever stored
// to them, and stores through computed pointers land on every cell the pointer
// can reach. Sets only grow, so a worklist runs this to completion.
//
// Loops are not unrolled. How often a loop runs follows from its counter, and how
// far a pointer moves in each round from what the loop adds to it; together that
// is where the pointer can lead.

#pragma once

#include "analysis.hpp"
#include "ranges.hpp"

#include <bitset>
#include <deque>

namespace gblanes {

class Values {
public:
    /// Start from every store in the program.
    Values(Analyzer& analyzer, const Stores& stores);

    /// Run until no set grows.
    void spread();

    /// Computed stores that could be anywhere because working it out took too long.
    size_t given_up = 0;
    /// Cells that are not followed along the paths any more because there are too many
    /// sets, and stack pointers of routines whose stack is not followed all the way up.
    mutable FxSet<Key> less_exact;

    /// Addresses of code that are stored through pointers to where a jump takes its address
    /// from, as when a task is given its first return address, and the bank that is selected
    /// where that is done, if it is known.
    std::map<Loc, std::optional<uint16_t>> planted(const Jump& j);
    /// Where a pointer used in scope `s` can lead.
    Ranges reach(ScopeId s, E addr);
    /// Whether `e` in scope `s` can be something that was in memory before the program has stored
    /// anything there. After power-up that is anything, and RAM of a cartridge can keep what was there
    /// when it ran the last time. The sets leave this out, because hardly a program relies on it.
    bool may_be_old(ScopeId s, E e);

    /// Values of a jump's destination, bank and table address.
    /// `slot` is the address in a table that `dest` was read from, if it is known.
    Solved solve(JumpId id, E dest, E bank, const Conds& conds, std::optional<E> slot = std::nullopt);

private:
    using Set = Rc<Ranges>;

    struct Atom {
        enum Tag : uint8_t {
            /// A register symbol, or a pair of them that belong together.
            Sym,
            Cell,
            /// Two adjacent cells with one number, by the address of the first,
            /// which holds the low byte or the high one.
            Word, Swapped,
            /// The address of computed store number `v`.
            Pointer,
            /// A stored tree, kept so that one change does not re-evaluate them
            /// all.
            Tree,
            /// Somebody who only wants to know: `reach` or `solve`.
            Question,
        };
        Tag tag;
        uint64_t v;
        bool operator==(const Atom&) const = default;
        friend void hash_into(Fx& fx, const Atom& a) {
            fx.add(a.tag);
            fx.add(a.v);
        }
    };

    /// Something a tree depends on: a symbol, or the two halves of a number, which
    /// have to change together. `low` is not used for a single symbol.
    struct Unknown {
        Atom atom;
        E e, low = 0;
        bool pair = false;
    };

    struct Def {
        E e;
        Conds conds;
        /// Comes around the loop that starts at the symbol's own scope.
        bool back = false;
    };
    /// A computed store: address, value, and the scope's conditions.
    struct Pointer {
        E addr, val;
        Conds conds;
        /// A byte that is stored together with the one above it, or the one below it. The two
        /// are also there as a word.
        bool lower = false, upper = false;
        /// For a word: the interrupts that can arrive between its halves.
        uint8_t exposed = 0;
        bool operator==(const Pointer&) const = default;
    };
    /// Least and most that something moves.
    using Shift = std::pair<int64_t, int64_t>;

    Analyzer& a;
    Arena& ar;
    FxMap<Atom, Set> sets;
    FxMap<Atom, FxSet<Atom>> users;
    /// What depends on a word whose halves do not always belong together, because an interrupt
    /// can come in between. What that makes is not in the sets.
    mutable FxSet<Atom> mixed;
    FxMap<Atom, std::vector<Def>> defs;
    std::deque<Atom> queue;
    FxSet<Atom> queued;
    std::vector<Pointer> pointers;
    /// The first scope with each of them.
    std::vector<ScopeId> stored_in;
    /// Computed stores by the pages they can reach, and the cells asked about.
    std::array<std::vector<uint32_t>, 256> landing;
    std::array<std::vector<Atom>, 256> asked;
    /// Pages that whole words are stored to through pointers.
    std::array<bool, 256> word_landing{};
    Words words;
    /// Results by tree and conditions, with the sets they were made from.
    struct Result {
        std::vector<std::pair<Atom, Set>> from;
        Set value;
    };
    FxMap<std::pair<E, uint64_t>, Result> computed;
    size_t remembered = 0;
    /// The sets looked up for the current result.
    std::vector<std::pair<Atom, Set>>* inputs = nullptr;
    FxMap<Atom, uint32_t> growth;
    /// An index into a table of pointers, and the values of it that are behind the end.
    struct Index {
        E e;
        std::bitset<0x100> behind;
    };
    /// One of the ways to a place where ways join: what holds on it, and what it makes of the
    /// symbols of that place, by their number in what is tried out.
    struct Way {
        Conds conds;
        std::vector<std::pair<size_t, E>> values;
    };
    /// By the tree that reads from the tables.
    FxMap<E, std::vector<Index>> tables_in;
    /// Whether one of the sets looked up since this was last cleared is `cut`.
    bool met_cut = false;
    /// How many symbols of each cell have a set, and of all that is on the stack of a routine.
    FxMap<Key, uint32_t> symbols_of;
    /// Bytes that are the lower half of an address and not one number with its upper half, as in
    /// `ldh [c], a` or if a loop counts with `inc e`, and the symbols that these come from. A loop moves
    /// such a pointer, too. Only if the upper half is $FF or not known.
    FxSet<E> low_bytes;
    /// Symbols of which `may_be_old` has found out that they are not.
    FxSet<E> never_old;
    /// The areas of memory that a pointer started in.
    FxMap<Atom, uint16_t> home;
    FxMap<E, std::optional<Atom>> moved;
    /// Rounds of a loop by counter and its first value.
    FxMap<std::pair<E, E>, uint32_t> rounds_from;
    /// What `through_loop` found, with the sets that it depends on.
    struct Rounds {
        std::vector<std::pair<Atom, Set>> from;
        std::optional<Ranges> value;
        bool pending = false;
        /// Whether it had waited in vain by then.
        bool waited = false;
        /// How often it took too many steps.
        uint32_t too_long = 0;
    };
    FxMap<E, Rounds> gone_through;
    /// Something a loop depends on has no values yet. It will be looked at again.
    bool pending = false;
    /// The loops that have waited for such a value until nothing else was left to do. They have to
    /// do without: a counter that the program never sets has no values at all. See `spread`.
    FxSet<Atom> waited;
    size_t steps = 0;
    /// Nodes evaluated and cells looked up; bounds the total effort.
    size_t work = 0;
    /// The same for going through loops. If that is used up, there will be more
    /// estimates, but it does not keep anything else from being worked out.
    size_t loop_work = 0;

    void wake(Atom x);
    void mix(Atom x) const;
    void uses(Atom user, Atom x);
    Set get(Atom x, Atom user);
    Ranges changed_halves(Atom word);
    bool set(Atom x, const Set& s);

    bool is_estimate(E e) const;
    bool are_halves(E hi, E lo) const;
    std::optional<Atom> atom(E e) const;
    std::optional<Atom> word_of(const Node& hi, const Node& lo) const;
    std::vector<Unknown> atoms(std::span<const E> roots) const;
    bool are_words(Key k) const {
        if (!a.can_be_word(k)) return false;
        return words.together.contains(a.leads.banks.any(k)) || word_landing[k >> 8 & 0xFF];
    }
    bool leads_to(const Ranges& addresses, uint16_t cell) const;
    std::optional<std::vector<Def>> sources(E e);
    bool follows_paths(const Node& n) const;
    std::optional<E> on_stack_of(E e) const;
    const std::vector<Def>* defs_of(Atom x);
    Set value_set(Atom user, E e, const Conds& conds);
    std::optional<Ranges> page_of(E addr) const;
    std::vector<uint16_t> copied_words(Atom user, const Pointer& p);
    Set compute(Atom user, E e, const Conds& conds);
    std::optional<Set> each_value(Atom user, E e);
    std::optional<Index> table_of(E hi, E lo) const;
    const std::vector<Index>& tables_of(E e);
    std::vector<std::vector<Way>> ways_to(std::span<const Unknown> unknowns);
    bool can_meet(const std::vector<std::vector<Way>>& joins, std::span<const Pin> env);
    std::optional<Atom> moved_from(E e);
    std::optional<std::vector<Row>> checked(Atom user, std::span<const E> roots, const Conds& conds, bool any = false);
    std::optional<std::vector<Row>> rows(Atom user, std::span<const E> roots, const Conds& conds);
    Set combine(Atom user, E e, std::span<const Pin> env);
    /// The size of what is read: a byte, or a word whose halves an interrupt can come between.
    enum class Size : uint8_t { Byte, Word, Halves };
    Set fetch_all(Atom user, const Ranges& at, E bank, std::span<const Pin> env, Size size);

    std::optional<ScopeId> loop_of(E e) const;
    std::optional<uint32_t> rounds(ScopeId h, Atom user);
    std::optional<Shift> shift(E e, E from, Atom user, std::vector<E>& path, std::vector<E>& loops);
    std::optional<Ranges> around_loop(Atom x, E e, const std::vector<Def>& all, const Ranges& start);
    std::optional<Ranges> through_loop(Atom x, E e);
    std::optional<Ranges> every_round(Atom x, E e, ScopeId h, bool& too_long);
    bool may_have_values(Atom x);
};

}  // namespace gblanes
