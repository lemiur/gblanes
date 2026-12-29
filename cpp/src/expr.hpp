// Abstract syntax trees for register and memory contents.
//
// Nodes live in an arena and are hash-consed: structurally equal trees share one
// id, so "do these two lanes disagree about register A?" starts with an integer
// comparison.
//
// Trees are lazy. What an instruction computes is recorded as it is written, with
// `make`: `$03 + $05` stays that. Only when something needs to know the value,
// `eval` works it out: it simplifies the tree as far as possible, down to a
// constant if everything in it is known. The result is stored with the tree, so
// that happens once. A tree never changes, so its value never goes stale; a cell
// that gets another tree gets one with a value of its own.
//
// Simplifying goes by rules, and what the rules miss is found by trying: if there
// are few enough unknown bits in a tree, it is worked out for every value they can
// have. That proves that it is always the same number, or always the same as one of
// its own parts. See `Trials`.
//
// "Evaluated" below means a tree that `eval` returned. The functions that look at
// the structure of a tree expect that kind.
//
// Ids are handed out in the order trees are first built, and lists of
// alternatives are sorted by id. So the order of calls that build trees is part
// of the behavior. C++ does not fix the order in which function arguments are
// evaluated: never build two trees in one argument list.

#pragma once

#include "disk.hpp"
#include "hash_map.hpp"
#include "rom.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace gblanes {

/// Index of a node in the arena.
using E = uint32_t;

/// Names a register, flag, controller register or memory cell.
///
/// `0..NREG` are the machine registers, `KEY_RET` is the return address a routine
/// was called with, `MEM | bank << 16 | addr` is a memory cell, and `SYM | expr`
/// is the cell at a symbolic address.
using Key = uint32_t;

namespace reg {
/// The last five belong to the cartridge: what was written to select a ROM and a RAM bank,
/// to switch the RAM on, and for the mode of an MBC1.
enum : uint32_t { A, B, C, D, E, H, L, FZ, FN, FH, FC, SP, IME, BANK_LO, BANK_HI, RAM_BANK, RAM_ON, BANK_MODE };
}
constexpr uint32_t NREG = 18;
constexpr Key KEY_RET = NREG;
/// Register pairs, used only to name things: BC, DE, HL.
constexpr Key KEY_PAIR = KEY_RET + 1;
constexpr Key MEM = 0x0100'0000;
constexpr Key SYM = 0x8000'0000;

constexpr Key mem_key(uint8_t bank, uint16_t addr) { return MEM | static_cast<Key>(bank) << 16 | addr; }
constexpr bool is_mem(Key k) { return k >> 24 == 1; }
constexpr bool is_sym(Key k) { return (k & SYM) != 0; }

enum class Op : uint8_t {
    /// `a` is the value.
    Const,
    // Symbols. Their definitions live in the analyzer's tables.
    /// Value of key `b` when routine `a` is entered.
    In,
    /// Value of key `b` where the parents of scope `a` disagree.
    Phi,
    /// Value of key `b` after call site `a` returns.
    Out,
    /// Read of key `b` at `c`, where an interrupt handler may have replaced `a`.
    Vol,
    /// Read of hardware register `a` at `b`.
    Hw,
    /// Power-up contents of key `a`.
    Init,
    /// Read of address `a` with ROM bank registers `b` (high:low) at `c`.
    Load,
    /// Short for the tree `c`, which is too long to repeat: what key `b` was given
    /// at `a`.
    Long,
    // 16-bit
    Concat, Add16, Hi, Lo,
    // 8-bit
    Add, Sub, And, Or, Xor, Not, Swap, Rlc, Rrc, Shl, Shr, Sra, Rl, Rr, Daa,
    /// `(z << 1 | n) << 6 | (h << 1 | c) << 4`: the F register.
    PackF,
    // 1-bit, except `Pair`, which is two bits
    IsZero, NotB, Bit, Pair,
    CarryAdd, HalfAdd, Borrow, HalfBorrow, CarryAdd16, HalfAdd16, DaaCarry,
};

constexpr bool is_symbol(Op op) { return op >= Op::In && op <= Op::Long; }

/// The name of a symbol's operator.
const char* name_of(Op op);

/// How many of `a`, `b`, `c` are operand trees.
int arity(Op op);

/// Evaluate an operator on known operands.
uint16_t apply(Op op, uint16_t a, uint16_t b, uint16_t c);

struct Node {
    Op op = Op::Const;
    uint32_t a = 0, b = 0, c = 0;
    bool operator==(const Node&) const = default;
};
inline void hash_into(Fx& fx, const Node& n) {
    hash_into(fx, n.op);
    hash_into(fx, n.a);
    hash_into(fx, n.b);
    hash_into(fx, n.c);
}

/// Trees with more unknown bits or more nodes than this are not worked out for
/// every value.
constexpr uint32_t MAX_TRIED_BITS = 16;
constexpr size_t MAX_TRIED_NODES = 64;

/// In place of when something was read: a pointer may have changed it at any time.
constexpr uint32_t SOMEWHERE = UINT32_MAX;

/// A node pinned to a number.
using Pin = std::pair<E, uint16_t>;

class Arena {
public:
    std::shared_ptr<const Rom> rom;

    explicit Arena(std::shared_ptr<const Rom> r) : rom(std::move(r)) {}

    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;

    size_t len() const { return nodes.size(); }
    Node node(E e) const { return nodes[e]; }
    /// Number of nodes in the tree, saturating.
    uint16_t weight(E e) const { return info[e].weight; }
    /// Built only from constants and `In` symbols, so a caller can substitute its
    /// own values and get an exact result.
    bool is_pure(E e) const { return info[e].pure; }

    /// The value of a constant. To learn the value of any tree, use `number`.
    std::optional<uint16_t> as_const(E e) const {
        const Node& n = nodes[e];
        if (n.op != Op::Const) return std::nullopt;
        return static_cast<uint16_t>(n.a);
    }
    bool is(E e, uint16_t v) const { return nodes[e].op == Op::Const && nodes[e].a == v; }

    E k(uint16_t v) { return intern({Op::Const, v, 0, 0}); }
    /// Make a symbol from its raw payload.
    E sym(Op op, uint32_t a, uint32_t b, uint32_t c) { return intern({op, a, b, c}); }
    /// The id of a symbol, if it was ever used.
    std::optional<E> find_symbol(Op op, uint32_t a, uint32_t b) const;

    // ----- Lazy trees: what registers and cells hold -----

    /// Build an operator node without evaluating anything. Only taking pairs of
    /// bytes apart, putting them back together, and operations whose operand
    /// cancels itself are simplified.
    E make(Op op, E a, E b = 0, E c = 0);
    /// A read of `addr`.
    E make_load(E addr, E bank, Loc at) { return intern({Op::Load, addr, bank, at}); }
    /// Like `subst`, for lazy trees.
    template <class F>
    E fill(E e, FxMap<E, E>& memo, F& f) {
        return rebuild<false>(e, memo, f);
    }

    // ----- Evaluating -----

    /// The simplest tree with the same value: a constant if it is known.
    E eval(E e);
    /// The value of a tree, if it is known.
    std::optional<uint16_t> number(E e) { return as_const(eval(e)); }

    // ----- Evaluated trees -----

    /// A read of `addr`. Reads of known ROM bytes become constants.
    E load(E addr, E bank, Loc at);
    /// Build an operator node, folding constants and cancelling inverses.
    E mk(Op op, E a, E b, E c);
    E un(Op op, E a) { return mk(op, a, 0, 0); }
    E bin(Op op, E a, E b) { return mk(op, a, b, 0); }

    /// Like `eval` for a condition, which nothing else will be made from: a constant
    /// whenever that can be proven.
    E truth(E e);
    /// Whether all of these conditions can be true or false as given at the same
    /// time. "No" is proven; "yes" can also mean that there is too much to try. The
    /// first condition matters most: others are left out if they have nothing to do
    /// with it, or if there would be too many unknown bits.
    bool possible(std::span<const std::pair<E, bool>> conds) const;
    /// The same with a solver instead of trying all values. It gives up on what is too hard,
    /// and says that it is possible.
    bool solvable(std::span<const std::pair<E, bool>> conds) const;

    // ----- When something was read -----
    //
    // `Hw`, `Load` and `Vol` say when something was read. Normally that is where the
    // instruction is: until it is walked again, paths have met, and nothing that it read
    // before has that name any more. But code that is executed can come by the same
    // instruction many times. Then each reading needs a name of its own, or two of them
    // would count as equal.

    /// While code is executed: a new name for what the instruction at `at` reads. `own`
    /// is up to the caller. All of them are gone when the next trial begins.
    uint32_t reading(Loc at, bool own) {
        running.push_back({at, own});
        return RUNNING | static_cast<uint32_t>(running.size() - 1);
    }
    bool has_readings() const { return !running.empty(); }
    uint32_t readings() const { return static_cast<uint32_t>(running.size()); }
    /// The reading that came `later` ones after this one, if it was by the same
    /// instruction.
    std::optional<uint32_t> later_reading(uint32_t when, uint32_t later) const {
        const uint32_t to = (when & ~RUNNING) + later;
        if (to >= running.size() || running[to].at != running[when & ~RUNNING].at) return std::nullopt;
        return RUNNING | to;
    }
    static uint32_t index_of(uint32_t when) { return when & ~RUNNING; }
    static bool is_running(uint32_t when) { return when != SOMEWHERE && (when & RUNNING) != 0; }
    bool is_own(uint32_t when) const { return running[when & ~RUNNING].n != 0; }
    /// Whether a tree has something in it that was read in the run that is going on.
    bool is_from_run(E e) const;
    /// Another reading by the instruction at `at`. The one with number 0 is the usual one.
    uint32_t repeated(Loc at, uint32_t n) { return n == 0 ? at : moment({at, n, 0}); }
    /// The reading by the instruction at `at` in the inlined copy `ctx` of the code
    /// around it. Two copies can run on one path, so they need different names.
    uint32_t in_copy(Loc at, uint32_t ctx) { return repeated(at, ctx == 0 ? 0 : IN_COPY | ctx); }
    Loc at_of(uint32_t when) const {
        if (when == SOMEWHERE) return when;
        if ((when & RUNNING) != 0) return running[when & ~RUNNING].at;
        return (when & REPEATED) != 0 ? moments[when & ~REPEATED].at : when;
    }
    uint32_t number_of(uint32_t when) const {
        return when != SOMEWHERE && (when & RUNNING) == 0 && (when & REPEATED) != 0 ? moments[when & ~REPEATED].n : 0;
    }
    /// Which copy a reading is from: 0 for code that is not inlined. Nothing if that is
    /// not known, because the code was executed.
    std::optional<uint32_t> copy_of(uint32_t when) const {
        if (is_running(when)) return std::nullopt;
        const uint32_t n = number_of(when) & ~BY_POINTER;
        if (n != 0 && (n & IN_COPY) == 0) return std::nullopt;
        return n & ~IN_COPY;
    }
    /// For what a call at `at` hands over: only a store through a pointer can have
    /// changed it, not an interrupt.
    uint32_t handing_over(Loc at, uint32_t ctx) { return repeated(at, BY_POINTER | (ctx == 0 ? 0 : IN_COPY | ctx)); }
    /// Whether interrupts are no reason for a symbol with this in place of a location.
    bool only_pointers(uint32_t when) const { return at_of(when) == SOMEWHERE || (number_of(when) & BY_POINTER) != 0; }
    /// The location, and which reading it is if there are several.
    std::string show_when(uint32_t when) const;

    // ----- Frames -----
    //
    // The name of a symbol says where it got its value, and means the last time that
    // happened. That is enough as long as all symbols in a tree are looked at from the
    // same point in time. Whoever follows the program backwards leaves that point: the
    // value that a loop's symbol had one round ago is made of symbols that mean what they
    // were one round ago. A frame tells those apart. Symbols in different frames have
    // nothing to do with each other, even if they are called the same. Everything that
    // the analysis keeps is in frame 0.

    /// The frame of a symbol. Power-up contents never change, so they have none.
    uint32_t frame_of(const Node& n) const {
        switch (n.op) {
            case Op::In: case Op::Phi: case Op::Out: case Op::Hw: return n.c;
            case Op::Load: case Op::Vol:
                return n.c != SOMEWHERE && (n.c & RUNNING) == 0 && (n.c & REPEATED) != 0
                           ? moments[n.c & ~REPEATED].frame
                           : 0;
            default: return 0;
        }
    }
    /// The same moment in another frame.
    uint32_t in_frame(uint32_t when, uint32_t frame);
    /// Evaluated trees: replace each symbol by `replace(symbol, node)`, unless that is
    /// nothing. Then it goes to the frame `frame(node)`. Unlike `subst`, this also looks
    /// inside of what a symbol hides.
    template <class F, class G>
    E reframe(E e, FxMap<E, E>& memo, const F& replace, const G& frame) {
        const Node n = node(e);
        if (n.op == Op::Const || n.op == Op::Init) return e;
        if (const E* r = memo.get(e)) return *r;
        E r = e;
        if (is_symbol(n.op)) {
            if (const std::optional<E> by = replace(e, n)) {
                r = *by;
            } else if (n.op == Op::Long) {
                const E full = reframe(n.c, memo, replace, frame);
                if (full != n.c) r = eval(intern({Op::Long, n.a, n.b, full}));
            } else {
                const uint32_t to = frame(n);
                switch (n.op) {
                    case Op::Hw: r = intern({Op::Hw, n.a, n.b, to}); break;
                    case Op::Vol: {
                        const E held = reframe(n.a, memo, replace, frame);
                        const uint32_t when = in_frame(n.c, to);
                        if (held != n.a || when != n.c) r = eval(intern({Op::Vol, held, n.b, when}));
                        break;
                    }
                    case Op::Load: {
                        const E addr = reframe(n.a, memo, replace, frame);
                        const E bank = reframe(n.b, memo, replace, frame);
                        const uint32_t when = in_frame(n.c, to);
                        if (addr != n.a || bank != n.b || when != n.c) r = load(addr, bank, when);
                        break;
                    }
                    default: r = intern({n.op, n.a, n.b, to}); break;
                }
            }
        } else {
            const int count = arity(n.op);
            const E a = reframe(n.a, memo, replace, frame);
            const E b = count >= 2 ? reframe(n.b, memo, replace, frame) : n.b;
            const E c = count >= 3 ? reframe(n.c, memo, replace, frame) : n.c;
            if (a != n.a || b != n.b || c != n.c) r = mk(n.op, a, b, c);
        }
        memo.insert(e, r);
        return r;
    }
    /// All symbols of an evaluated tree in one frame.
    E in_frame_only(E e, uint32_t frame) {
        FxMap<E, E> memo;
        return reframe(
            e, memo, [](E, const Node&) -> std::optional<E> { return std::nullopt; },
            [&](const Node&) { return frame; });
    }

    // ----- Undoing -----

    /// Start a computation most of whose trees will not be needed afterwards.
    void begin_trial();
    bool on_trial() const { return trial.has_value(); }
    /// Whether `e` can be gone when that computation ends.
    bool made_on_trial(E e) const { return trial && e >= *trial; }
    /// End it. Of the trees made since, only what `roots` consist of is kept.
    /// Returns their new numbers.
    FxMap<E, E> end_trial(const std::vector<E>& roots);

    /// How far an address moves when the index in it grows by one.
    uint32_t scale(E e) const;
    /// Split an address into a base and a constant offset. A constant has no base.
    std::pair<std::optional<E>, uint16_t> base_offset(E e) const;
    /// Whether address `b` is the byte after `a`.
    bool follows(E a, E b) const;
    /// Whether a symbolic address is relative to some stack pointer.
    bool is_stack_addr(E e) const;
    /// Number of bits a value can occupy.
    uint32_t bits(E e) const;

    /// Distinct symbols in some trees, in depth-first order.
    std::vector<E> symbols(std::span<const E> roots) const;
    std::vector<E> symbols(E root) const { return symbols(std::span(&root, 1)); }
    /// The same without those that are only in the address or bank of a read.
    std::vector<E> outer_symbols(E root) const { return find_symbols(std::span(&root, 1), false); }

    /// Rebuild a tree with symbols replaced by `f(symbol, node)`, which returns
    /// nothing for those that stay. Loads are rebuilt too, so one whose address
    /// becomes known turns into the ROM byte.
    template <class F>
    E subst(E e, FxMap<E, E>& memo, F& f) {
        return rebuild<true>(e, memo, f);
    }

    /// Evaluate with one symbol set to a number. Nothing if anything else in the
    /// tree is unknown.
    std::optional<uint16_t> eval_with(E e, E sym, uint16_t val, FxMap<E, std::optional<uint16_t>>& memo) const;
    /// Evaluate with several nodes pinned to numbers. Nothing if that is not
    /// enough, or if RAM is read.
    std::optional<uint16_t> eval_env(E e, std::span<const Pin> env) const;

    /// What a load gives if its address is a known ROM location.
    std::optional<uint16_t> rom_word(uint16_t a, std::optional<uint16_t> regs) const;

    using Namer = std::function<std::string(E, const Node&)>;
    /// Render a tree. `name` supplies the text for each symbol.
    std::string show(E e, const Namer& name) const {
        std::string s;
        write(e, 0, name, s);
        return s;
    }

private:
    struct Info {
        /// The evaluated tree plus one, or 0 if nobody has asked yet.
        uint32_t value;
        uint16_t weight;
        bool pure;
    };
    struct Moment {
        Loc at;
        uint32_t n;
        uint32_t frame = 0;
        bool operator==(const Moment&) const = default;
        friend void hash_into(Fx& fx, const Moment& m) {
            fx.add(m.at);
            fx.add(m.n);
            if (m.frame != 0) fx.add(m.frame);
        }
    };
    std::vector<E> find_symbols(std::span<const E> roots, bool inside_reads) const;
    uint32_t moment(const Moment& m);
    /// A location needs 25 bits.
    static constexpr uint32_t RUNNING = 0x8000'0000, REPEATED = 0x4000'0000;
    /// Part of a number: see `handing_over` and `in_copy`.
    static constexpr uint32_t BY_POINTER = 0x2000'0000, IN_COPY = 0x1000'0000;
    std::vector<Moment> moments, running;
    FxMap<Moment, uint32_t> moment_ids;
    DiskArray<Node> nodes;
    DiskArray<Info> info;
    /// Hash table of nodes: their numbers plus one, or 0 for a free slot.
    DiskArray<uint32_t> table;
    /// First tree of the trial that is running, if any.
    std::optional<E> trial;
    /// Older trees that were evaluated since it began.
    std::vector<E> valued;
    /// What `solvable` has found out.
    mutable std::map<std::vector<std::pair<E, bool>>, bool> solved;

    static uint64_t hash(const Node& n) {
        Fx fx;
        hash_into(fx, n);
        return fx.finish();
    }
    E intern(const Node& n);
    void set_value(E e, E value);
    /// Whether `eval` has nothing left to do.
    bool is_evaluated(E e) const;
    /// Finish an evaluated tree that no rule simplifies any further: what trying
    /// every value shows it to be.
    E settle(E e);
    bool belongs_to_word(const Node& n) const;
    E simplify(Op op, E a, E b, E c);
    void grow_table();
    void unlink(E e);
    template <bool EVALUATED, class F>
    E rebuild(E e, FxMap<E, E>& memo, F& f) {
        const Node n = node(e);
        if (n.op == Op::Const) return e;
        if (const E* r = memo.get(e)) return *r;
        std::optional<E> r;
        if (is_symbol(n.op)) r = f(e, n);
        if (!r) {
            const int count = arity(n.op);
            r = e;
            if (count > 0) {
                const E a = rebuild<EVALUATED>(n.a, memo, f);
                const E b = count >= 2 ? rebuild<EVALUATED>(n.b, memo, f) : n.b;
                const E c = count >= 3 ? rebuild<EVALUATED>(n.c, memo, f) : n.c;
                if (a != n.a || b != n.b || c != n.c) {
                    r = EVALUATED ? mk(n.op, a, b, c) : n.op == Op::Load ? make_load(a, b, c) : make(n.op, a, b, c);
                }
            }
        }
        memo.insert(e, *r);
        return *r;
    }
    std::optional<std::pair<std::vector<E>, uint16_t>> terms(E e) const;
    E sum(const std::vector<E>& terms, uint16_t k);
    std::optional<E> cancel(E a, E b);
    std::optional<E> join_bytes(E hi, E lo);
    void write(E e, int prec, const Namer& name, std::string& out) const;
};

/// Whether two nodes are the halves of one register pair.
bool is_register_pair(const Node& hi, const Node& lo);

}  // namespace gblanes
