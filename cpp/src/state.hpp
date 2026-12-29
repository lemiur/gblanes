// Virtual machine state and the effect of one instruction on it.
//
// Registers and cells hold lazy trees (see expr.hpp): an instruction records what
// it computes, not the result. A value is read when it is used as an address or
// decides a branch. From then on the register holds the value instead of the
// tree. Registers for which `read_at_once` holds are always evaluated.

#pragma once

#include "decode.hpp"
#include "expr.hpp"
#include "flat_set.hpp"
#include "pmap.hpp"
#include "ranges.hpp"
#include "rom.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace gblanes {

/// What the machine state means by "whatever it held on entry".
struct Origin {
    /// The routine whose inputs absent cells are. Without one it is the program
    /// itself, and absent cells hold their power-up contents.
    std::optional<uint32_t> routine;
};

/// Memory cells interrupt handlers write, with the ASTs they leave there.
using Volatile = FxMap<Key, std::vector<E>>;

using Registers = std::array<E, NREG>;

/// These always hold evaluated trees: the hardware looks at them all the time.
constexpr bool read_at_once(uint32_t r) { return r >= reg::SP; }

/// Bits of a register that are 1 whenever it is read, whatever was written.
uint8_t unused_bits(uint16_t a, bool cgb);

/// Whether the hardware puts something in this cell that the program did not store there.
bool changes_by_itself(uint16_t a, bool cgb);
/// Whether what is read at `a` is what was written there last.
bool reads_back(const Rom& rom, uint16_t a, bool cgb);
/// The bank of work RAM that a value of `SVBK` selects.
E selected_work_bank(Arena& ar, E v);

/// Where a computed address leads, going by the values it can have.
struct Pointer {
    Ranges reach;
    /// `cells` is all of it: there are values, and few enough.
    bool narrow = false;
    /// The address, if there is only one.
    std::optional<uint16_t> only;
    /// The RAM cells it can lead to, as a set.
    PMap cells;
};
/// By the scope that uses the address, and its tree.
using Pointers = FxMap<std::pair<uint32_t, E>, Pointer>;

/// Memory that exists several times at the same addresses. A cell there has the number of its
/// bank in its key, or `ANY` if that is not known: then it is the one that is selected at the
/// moment, whichever that is. A store to it can also change a cell whose bank is known, and
/// the other way around. Once another bank is selected it is another cell.
struct Banks {
    static constexpr uint8_t ANY = 0xFF;
    /// Only in `State::blurred`: all cells at this address whose bank is known.
    static constexpr uint8_t KNOWN = 0xFE;
    /// How many banks the cartridge's RAM has and work RAM from `$D000` on. 0 means that they
    /// need not be told apart.
    uint8_t cart = 0, work = 0;

    bool switched(uint16_t a) const {
        return (cart != 0 && a >= 0xA000 && a < 0xC000) || (work != 0 && a >= 0xD000 && a < 0xE000);
    }
    bool switched(Key k) const { return is_mem(k) && switched(static_cast<uint16_t>(k)); }
    /// The same address in an unknown bank. What pointers and handlers can change is kept
    /// like that.
    Key any(Key k) const { return switched(k) ? mem_key(ANY, static_cast<uint16_t>(k)) : k; }
    /// Whether what is in this cell depends on what is selected.
    bool selected(Key k) const { return switched(k) && (k >> 16 & 0xFF) == ANY; }
    static Key known(Key k) { return mem_key(KNOWN, static_cast<uint16_t>(k)); }
    /// All keys that can be the same cell.
    std::vector<Key> alike(Key k) const;
    /// Call `each` for the parts of a block that lie in such an area.
    template <class F>
    void parts(Key k, int size, const F& each) const {
        // Areas start and end at a multiple of this size.
        constexpr int WHOLE = 12;
        if (size <= WHOLE) {
            if (switched(k)) each(k, size);
            return;
        }
        parts(k, size - 1, each);
        parts(k + (Key{1} << (size - 1)), size - 1, each);
    }
    /// The first address and the size, as a power of two, of the area that `a` is in.
    static std::pair<uint16_t, int> area(uint16_t a) {
        return a < 0xC000 ? std::pair(uint16_t{0xA000}, 13) : std::pair(uint16_t{0xD000}, 12);
    }
};

/// What of `blurred` still counts if the bank that was selected in the area of `a` is selected
/// again. Selecting another one marks all of the area. A store marks its cell under the number
/// of a bank, too, or as `KNOWN`; `mem` and `blurred` are from the same state.
PMap without_switches(const Banks& banks, uint16_t a, const PMap& mem, PMap blurred);

/// What the interrupt handlers change. They are numbered like the bits of `IE`.
struct Handlers {
    /// Which of them write a cell. Cells whose bank matters are listed as `Banks::ANY`.
    FxMap<Key, uint8_t> writers;
    std::array<PMap, 5> cells;
    /// The registers they do not restore, one bit for each.
    std::array<uint32_t, 5> registers{};
    /// Which of them can change what is behind a computed address.
    FxMap<E, uint8_t> behind;
    /// Those that the program can enable at all, by anything that it stores in `IE`.
    uint8_t enabled = 0;

    uint8_t write(const Banks& banks, Key k) const {
        const uint8_t* who = writers.get(banks.any(k));
        return who ? *who : uint8_t{0};
    }
};

/// The RAM cells that computed addresses can lead to, wherever they are used.
struct Leads {
    Banks banks;
    FxMap<E, PMap> to;
    /// Addresses that can lead to more than what is in `to`.
    FxSet<E> wide;
    /// All cells in `to`.
    PMap all;
    /// Addresses where something else can be read than what was stored: see `can_lose`.
    FxSet<E> fleeting;
    /// Addresses where only the lower half of it is certain to be the same: see `can_halve`.
    FxSet<E> halved;

    /// All cells an address can lead to. Null if that is not known.
    const PMap* of(E addr) const { return wide.contains(addr) ? nullptr : to.get(addr); }
};
/// Whether two maps have a cell in common.
bool share_cells(const PMap& a, const PMap& b);

/// A read through a pointer: what it gives, and memory at that time.
struct Loaded {
    E tree;
    E addr;
    PMap mem, blurred;
};

/// What a computation found in memory and registers, and what it changed there.
/// With the same findings it would do the same again.
struct Trace {
    /// Content of the cells it read, if it had not stored them itself.
    PMap found, blurred;
    FxSet<Key> looked_at;
    FxSet<Key> written;
    /// The cells it stored to, every time that it did.
    std::vector<Key> stores;
    /// One bit for each register.
    uint32_t needed = 0, changed = 0;
};
/// In a `Trace`: nothing was known about the cell.
constexpr Content NOTHING{UINT32_MAX, 2};

/// The registers an instruction reads and those it writes, one bit for each.
std::pair<uint32_t, uint32_t> registers_of(const Instr& i);
/// Whether it stores to memory. Calls are not counted.
bool stores_to_memory(const Instr& i);

/// See `Log::settled`.
struct Settled {
    Loc at;
    E addr;
    bool writes;
};

/// What can happen between the stores of a straight piece of code. A word is stored and read
/// in two halves, and this tells who can see or change it in between.
struct Between {
    /// For each of `Log::writes`, the interrupts that can arrive before the next one: see
    /// `State::exposure`. The same for `Log::wild_values`, as far as the code itself did that.
    std::vector<uint16_t> exposed, wild_exposed;
    /// The instruction that stored last. Nothing comes between two stores by the same one.
    Loc stored_at = SOMEWHERE;
    /// What the code read itself, after how many stores: a cell, or that at a computed address.
    std::vector<std::pair<uint32_t, Key>> looks;
    /// Where it called something or waited for an interrupt: after how many of both.
    struct Cut {
        uint32_t writes, wild;
    };
    std::vector<Cut> cuts;
    /// Halves of a word that were both there at one moment: the first cell, when the low one
    /// was read, and when the high one.
    struct Whole {
        Key at;
        std::pair<uint32_t, uint32_t> when;
    };
    std::vector<Whole> whole;
    /// The last read through a pointer, with its name, as long as no interrupt can have changed
    /// anything there since.
    std::optional<std::pair<E, uint32_t>> last_read;
};

/// The part of its stack that code stores to, counted from the stack pointer that its routine
/// starts with. The caller's return address is at 0.
struct StackUse {
    int low = 0, high = -1;
    bool empty() const { return low > high; }
    void add(int first, int last) {
        low = empty() ? first : std::min(low, first);
        high = std::max(high, last);
    }
    bool operator==(const StackUse&) const = default;
};

/// Side effects of execution that are not part of the state.
struct Log {
    std::vector<Key> reads;
    std::vector<std::pair<Key, E>> writes;
    /// Only for code that is walked.
    Between between;
    std::vector<Loaded> loads;
    /// Writes through pointers that can lead to several places.
    std::vector<std::pair<Loc, E>> wild;
    /// The same writes: address and value.
    std::vector<std::pair<E, E>> wild_values;
    /// Uses of a computed address that has only one value as far as is known, and
    /// whether they write.
    std::vector<Settled> settled;
    /// Registers at each `halt`, which is where interrupts usually arrive.
    std::vector<Registers> halts;
    /// Other code runs here.
    void cut() {
        between.last_read.reset();
        between.cuts.push_back({static_cast<uint32_t>(writes.size()), static_cast<uint32_t>(wild_values.size())});
    }
    /// Where the code looked at its own return address or above it.
    std::optional<Loc> touched_return;
    StackUse stack;
    /// Stores on a stack whose place depends on the way there: the instruction and the address.
    std::vector<std::pair<Loc, E>> pushed;
    /// Another RAM bank was selected, and it is not known which one it was before.
    bool left_bank = false;
    /// While code is executed: it has stored through an address that it had read in this very
    /// run. No list says where that leads, so it can have changed any cell.
    bool astray = false;
};

/// Everything `exec` needs besides the state.
struct Env {
    Arena& ar;
    Log& log;
    Origin origin;
    const Handlers& handlers;
    /// What is known about computed addresses in this scope, and about each such
    /// address wherever it is used.
    const Pointers& pointers;
    const Leads& leads;
    uint32_t scope;
    /// Whether the routine can be entered with interrupts on.
    bool ime_on_entry;
    bool cgb;
    /// The Color WRAM bank, if the program only ever uses one.
    std::optional<uint8_t> wram_bank;
    Loc at;
    /// Operand of the instruction, if it is in RAM and computed at run time.
    std::optional<E> operand = std::nullopt;
    Trace* trace = nullptr;
    /// The code is being executed, not walked: it can read the same thing repeatedly.
    bool executing = false;
    /// Nothing that was called meanwhile is running.
    bool own = true;
    /// Which inlined copy of the code is being walked.
    uint32_t copy = 0;

    /// The name for what is read now.
    uint32_t now() const { return executing ? ar.reading(at, own) : ar.in_copy(at, copy); }
};

/// Whether `k` is a cell at a symbolic address that is not on the stack.
inline bool is_loose(const Arena& ar, Key k) { return is_sym(k) && !ar.is_stack_addr(k & ~SYM); }

/// The value a key has before anything writes it.
E initial(Arena& ar, Origin origin, bool cgb, Key k);

/// The tree for what a map says about a cell. A kind can have a frame in its upper bits.
E tree_of(Arena& ar, Key k, Content c);
/// The other way around: recognizes a cell's own symbols, so that maps can store
/// runs of them as one.
Content content_of(const Arena& ar, Key k, E v);

/// Whether a byte that is pushed at `a` is certain to be there when it is popped again. RAM of the
/// cartridge is taken to be switched on.
bool can_hold_stack(const Rom& rom, uint16_t a, bool cgb);
/// Whether what is stored at one of these addresses can be something else when it is read.
bool can_lose(const Rom& rom, const Ranges& reach, bool cgb);
/// Whether one of these addresses only keeps the lower four bits of what is stored there.
bool can_halve(const Rom& rom, const Ranges& reach);
/// What is read where only the lower half of `v` was kept. `open` stands for the upper half.
E half_kept(Arena& ar, E v, E open);

/// ASTs for every register, plus the memory cells written so far. A cell that is
/// absent still holds whatever it held when the routine was entered; this is the
/// only way to say so, which is why `set` needs to know the origin.
struct State {
    Registers r{};
    PMap mem;
    /// Cells that may have changed since `mem` was last told, because of a store
    /// through a pointer that can lead to them among others. That includes cells at
    /// symbolic addresses, which are also in `mem`.
    PMap blurred;

    bool operator==(const State&) const = default;

    /// Registers as the boot ROM leaves them.
    static State at_reset(Arena& ar, bool cgb);
    /// Everything unknown: each register is an input of routine `f`.
    static State at_entry(Arena& ar, uint32_t f);

    /// What a register or cell holds. A cell that a pointer may have changed gives a
    /// symbol; `at` says when it was looked at, if that is known.
    E get(Arena& ar, Origin origin, bool cgb, const Leads& leads, Key k, uint32_t at = SOMEWHERE) const;
    /// What was last stored in it for certain.
    E stored(Arena& ar, Origin origin, bool cgb, Key k) const;
    void set(const Arena& ar, Origin origin, Key k, E v);
    /// The same for all cells of a block.
    void set(const Arena& ar, Origin origin, Key k, int size, Content c);

    E bank_expr(Arena& ar) const { return ar.make(Op::Concat, r[reg::BANK_HI], r[reg::BANK_LO]); }
    /// The ROM bank mapped at `$4000`, if known.
    std::optional<uint16_t> bank(const Arena& ar) const;
    void set_bank(Arena& ar, uint16_t bank);

    /// Whether something may have changed `k` since `mem` was told what it holds.
    bool is_blurred(const Leads& leads, Key k) const {
        if (blurred.empty()) return false;
        return blurred.contains(k) ||
               (leads.banks.switched(k) && !leads.banks.selected(k) && blurred.contains(Banks::known(k)));
    }
    /// Something may have been stored in these cells, in whichever bank they are.
    void blur(const Leads& leads, const PMap& cells);
    /// Something is stored in `k`, which can be another name for a cell that `mem` knows.
    /// `each` is told the keys whose content that changes.
    void meet(const Leads& leads, Key k, const std::function<void(Key)>& each);
    /// The same for a whole block of cells.
    void meet(const Leads& leads, Key k, int size);
    /// Another bank was selected in the area that `a` is in.
    void switch_bank(const Arena& ar, const Leads& leads, uint16_t a, const std::function<void(Key)>& each);
    /// The key of the cell at RAM address `a`. `at` gives the content of a register in memory.
    Key key_of(Arena& ar, const Leads& leads, bool cgb, std::optional<uint8_t> wram_bank, uint16_t a,
               const std::function<E(Key)>& at) const;

    /// Whether a store through a pointer that `mem` remembers may have hit `k`.
    bool may_be_hit(const Arena& ar, const Leads& leads, Key k) const;
    /// Whether a store to one of two different symbolic addresses can hit the other.
    static bool may_meet(const Arena& ar, const Leads& leads, E a, E b);
    /// Forget what is behind each pointer that can lead to a cell that is about to
    /// change: `hit` is given the cells it can lead to. Returns what was forgotten.
    std::vector<Key> separate(const Arena& ar, const Leads& leads, const std::function<bool(const PMap&)>& hit);
    /// After a store to the symbolic address `addr`: what is behind another pointer,
    /// out of those in `among`, may have been changed by it.
    void blur_others(const Arena& ar, const Leads& leads, E addr, const PMap& among);
    /// Which interrupts can arrive now, one bit for each: none if they are off, and only those
    /// in `IE` if that is known.
    uint8_t arriving(Env& env) const;
    /// The same for `Between::exposed`. If that depends on whether they are on when the routine
    /// is entered, it is in the upper byte. The bit `ON` says that they can be on at all.
    uint16_t exposure(Env& env) const;
    static constexpr uint8_t ON = 0x20;
    /// These interrupts can no longer arrive. What they may have changed until now is not
    /// known any more.
    void stop_expecting(Env& env, uint8_t gone);
    /// The program waits, so this is where interrupts arrive. What their handlers do not
    /// restore is different afterwards.
    void after_interrupts(Env& env, uint8_t mask);

    /// The tree of a pair: 0 BC, 1 DE, 2 HL, 3 SP.
    E pair(Arena& ar, int i) const;
    /// Read a pair, usually to use it as an address.
    E value(Arena& ar, int i);

    /// `addr` has to be evaluated.
    E read8(Env& env, E addr) const;
    /// The same for the program itself. While nothing else can change the cell, it goes on
    /// holding what was read.
    E load(Env& env, E addr);
    void write8(Env& env, E addr, E v) { store(env, addr, v); }

    void push(Env& env, E hi, E lo);
    /// The word on top of the stack.
    E top(Env& env) const;
    /// Pop a word. The vacated stack cells are forgotten, since nothing reads
    /// below the stack pointer.
    E pop(Env& env);

    /// Read the 1-bit flag a condition tests. Also returns the value that
    /// satisfies the condition.
    std::pair<E, bool> condition(Arena& ar, Cond c);

    /// Execute an instruction that does not transfer control.
    void exec(Env& env, const Instr& i);

private:
    E cell(Env& env, Key k) const {
        look(env, k);
        return stored(env.ar, env.origin, env.cgb, k);
    }
    /// Note that the content of `k` is about to be used, or replaced.
    void look(Env& env, Key k) const;
    /// Which interrupts `IE` lets through. If that is not known, it is made of what the program stores
    /// there.
    uint8_t enabled(Env& env) const;
    /// Whether a cell can hold something else than `mem` says.
    bool unsure(Env& env, Key k) const;
    static void touch(Env& env, Key k) {
        if (!env.trace) return;
        env.trace->written.insert(k);
        env.trace->stores.push_back(k);
    }
    /// The cell that RAM address `a` refers to.
    Key cell_at(Env& env, uint16_t a) const;
    /// Like `read8`. If only half of what the cell holds can be read, `whole` is all of it.
    E read(Env& env, E addr, std::optional<E>& whole) const;
    void store(Env& env, E addr, E v);
    void write_mbc(Env& env, uint16_t a, E v);
    void set_pair(Arena& ar, int i, E v);
    E r8(Env& env, int i);
    void set_r8(Env& env, int i, E v);
    void set_flags(Arena& ar, E z, uint16_t n, E h, E c);
    void alu(Arena& ar, int y, E v);
    E shift(Arena& ar, int y, E v);
    E flags_byte(Arena& ar) const;
    void exec_cb(Env& env, const Instr& i);
    void exec_plain(Env& env, const Instr& i);
};

}  // namespace gblanes
