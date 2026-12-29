#include "values.hpp"

#include <algorithm>
#include <bit>
#include <iterator>
#include <unordered_set>
#include <utility>

namespace gblanes {

namespace {

/// Sets with more values than this are not tried one by one.
constexpr size_t MAX_SET = 1024;
/// Sets with more runs than this are made coarser.
constexpr size_t MAX_RUNS = 512;
/// Most assignments to try one by one before falling back to set arithmetic.
constexpr size_t MAX_PRODUCT = 1024;
/// How often a set can grow before it is taken to be a counter or a pointer that
/// walks on and on.
constexpr uint32_t MAX_GROWTH = 20;
constexpr size_t MAX_WORK = 20'000'000'000;
constexpr size_t MAX_LOOP_WORK = 2'000'000'000;
/// The most bytes of ROM to look at for one read.
constexpr size_t MAX_READ = 0x80000;
/// Trees with more nodes than this are not tried with every assignment.
constexpr uint16_t MAX_NODES = 300;
/// Parts of trees with more nodes than this are evaluated on their own.
constexpr uint16_t MAX_PIECE = 60;
/// Most combinations to try for an address.
constexpr size_t MAX_REACHES = 0x2000;
/// Limits for going through a loop with numbers: scopes that lead to each other,
/// symbols to follow, combinations to start with, and steps from scope to scope.
constexpr size_t MAX_WAYS = 64;
constexpr size_t MAX_FOLLOWED = 24;
constexpr size_t MAX_STARTS = 256;
constexpr size_t MAX_TAKEN = 0x10000;
/// How often to let that many steps go to waste, not counting the last chance.
constexpr uint32_t MAX_TOO_LONG = 3;
/// A cell is followed along every path, which can be a symbol for each routine that leaves it
/// alone. From this many sets on, only so many symbols of each cell are followed.
constexpr size_t MANY_SETS = 200'000;
constexpr uint32_t MAX_SYMBOLS = 16;
/// The same for all that is relative to the stack of one routine. If a routine seems to
/// call itself, there is no end to what lies above its return address.
constexpr uint32_t MAX_ON_STACK = 4096;
/// Things to find values for, in case new ones keep coming up.
constexpr size_t MAX_SETS = 3'000'000;
/// Inputs and runs of remembered results; some 20 bytes each.
constexpr size_t MAX_REMEMBERED = 20'000'000;

using Set = Rc<Ranges>;

Set one(uint16_t v) { return Set::make(Ranges(v)); }

Set limited(Ranges r) {
    r.coarsen(MAX_RUNS);
    return Set::make(std::move(r));
}

/// All values that fit in this many bits.
Set everything(uint32_t bits) { return Set::make(Ranges::all(std::min(bits, 16u))); }

/// The set `now` grew out of `old` and will go on growing. If these are
/// addresses, assume that it stops at the end of the memory it is in.
/// With `fill`, holes are closed as well.
Ranges widened(const Ranges& old, const Ranges& now, bool fill) {
    std::vector<std::pair<uint32_t, uint32_t>> more;
    uint32_t start = 0;
    for (const uint16_t end : AREA_ENDS) {
        std::optional<uint32_t> low, high, old_low, old_high;
        const auto bounds = [&](const Ranges& r, std::optional<uint32_t>& lo, std::optional<uint32_t>& hi) {
            for (const auto& run : r.runs()) {
                if (run.last < start || run.first > end) continue;
                if (!lo) lo = std::max<uint32_t>(run.first, start);
                hi = std::min<uint32_t>(run.last, end);
            }
        };
        bounds(now, low, high);
        bounds(old, old_low, old_high);
        if (low && old_low) {
            if (*high > *old_high) more.emplace_back(*high, end);
            if (*low < *old_low) more.emplace_back(start, *low);
            if (fill) more.emplace_back(*low, *high);
        }
        start = uint32_t{end} + 1;
    }
    Ranges r = now;
    if (more.empty()) return r;
    // It goes on in the same steps, until something says otherwise.
    const Common before = now.common().low();
    r.add_all(std::move(more));
    r.restrict_to(before);
    r.estimated = true;
    return r;
}

/// Keeps a product of set sizes from overflowing.
size_t times(size_t a, size_t b) { return b != 0 && a > SIZE_MAX / b ? SIZE_MAX : a * b; }

constexpr int32_t UNKNOWN = -1;

/// Trees as a list of steps, to be worked out many times for different numbers in
/// place of some of their nodes. Like `Arena::eval_env`, but much faster.
class Steps {
public:
    /// `given` are the nodes that numbers will be given for.
    Steps(const Arena& arena, const std::vector<E>& given_nodes) : ar(arena), given(given_nodes) {}

    /// Add a tree. Returns which step works it out.
    size_t add(E e) {
        if (const size_t* known = at.get(e)) return *known;
        Step s{};
        const auto is_given = std::find(given.begin(), given.end(), e);
        const Node n = ar.node(e);
        const int count = arity(n.op);
        if (is_given != given.end()) {
            s.kind = Step::Given;
            s.a = static_cast<uint32_t>(is_given - given.begin());
        } else if (n.op == Op::Const) {
            s.kind = Step::Number;
            s.a = n.a;
        } else if (count == 0) {
            s.kind = Step::Unknown;
        } else {
            s.kind = n.op == Op::Load ? Step::Read : Step::Apply;
            s.op = n.op;
            s.a = static_cast<uint32_t>(add(n.a));
            if (count >= 2) s.b = static_cast<uint32_t>(add(n.b));
            if (count >= 3) s.c = static_cast<uint32_t>(add(n.c));
        }
        list.push_back(s);
        at.insert(e, list.size() - 1);
        return list.size() - 1;
    }
    size_t size() const { return list.size(); }

    /// Work out the steps from `first` up to `last`; those before are done.
    void run(size_t first, size_t last, const std::vector<int32_t>& numbers, std::vector<int32_t>& v) const {
        if (v.size() < list.size()) v.resize(list.size());
        for (size_t i = first; i < last; i++) {
            const Step& s = list[i];
            switch (s.kind) {
                case Step::Given: v[i] = numbers[s.a]; break;
                case Step::Number: v[i] = static_cast<int32_t>(s.a); break;
                case Step::Unknown: v[i] = UNKNOWN; break;
                case Step::Read: {
                    const int32_t bank = v[s.b];
                    const auto r = v[s.a] == UNKNOWN ? std::nullopt
                                                     : ar.rom_word(static_cast<uint16_t>(v[s.a]),
                                                                   bank == UNKNOWN ? std::nullopt : std::optional(static_cast<uint16_t>(bank)));
                    v[i] = r ? *r : UNKNOWN;
                    break;
                }
                case Step::Apply: {
                    const int count = arity(s.op);
                    const int32_t x = v[s.a], y = count >= 2 ? v[s.b] : 0, z = count >= 3 ? v[s.c] : 0;
                    v[i] = x == UNKNOWN || y == UNKNOWN || z == UNKNOWN
                               ? UNKNOWN
                               : apply(s.op, static_cast<uint16_t>(x), static_cast<uint16_t>(y), static_cast<uint16_t>(z));
                    break;
                }
            }
        }
    }

private:
    struct Step {
        enum Kind : uint8_t { Given, Number, Unknown, Read, Apply } kind;
        Op op;
        uint32_t a, b, c;
    };
    const Arena& ar;
    const std::vector<E>& given;
    std::vector<Step> list;
    FxMap<E, size_t> at;
};

/// Conditions that have to hold together.
class Tests {
public:
    Tests(const Arena& ar, const std::vector<E>& given) : steps(ar, given) {}

    /// `old` is for what was decided before the loop.
    void add(E e, bool want, bool old = false) {
        const size_t step = steps.add(e);
        tests.push_back({step, steps.size(), want, old});
    }
    size_t size() const { return steps.size(); }
    /// Whether none of them is known to fail. Sets `open` if that is because the
    /// result of one is not known.
    bool pass(const std::vector<int32_t>& numbers, std::vector<int32_t>& v, bool& open) const {
        size_t done = 0;
        bool unknown = false;
        for (const auto& [step, end, want, old] : tests) {
            steps.run(done, end, numbers, v);
            done = end;
            if (v[step] != UNKNOWN && (v[step] == 1) != want) return false;
            unknown = unknown || (v[step] == UNKNOWN && !old);
        }
        open = open || unknown;
        return true;
    }

private:
    struct Test {
        size_t step, end;
        bool want, old;
    };
    Steps steps;
    std::vector<Test> tests;
};

/// Whether a node is a symbol for a memory cell.
bool is_cell(const Node& n) {
    return (n.op == Op::In || n.op == Op::Phi || n.op == Op::Out || n.op == Op::Vol) && is_mem(n.b);
}

}  // namespace

// ----- Sets -----------------------------------------------------------------

void Values::wake(Atom x) {
    if (queued.insert(x)) queue.push_back(x);
}

/// Note that `x` depends on a word whose halves an interrupt can come between, and with it
/// everything that depends on `x`.
void Values::mix(Atom x) const {
    std::vector<Atom> todo{x};
    while (!todo.empty()) {
        const Atom now = todo.back();
        todo.pop_back();
        if (!mixed.insert(now)) continue;
        if (const auto* who = users.get(now)) {
            for (const Atom& u : *who) todo.push_back(u);
        }
    }
}

/// `user` depends on `x`.
void Values::uses(Atom user, Atom x) {
    users[x].insert(user);
    if (mixed.contains(x)) mix(user);
}

/// The current set of an atom, noting who has to know when it grows.
Set Values::get(Atom x, Atom user) {
    uses(user, x);
    if (const Set* s = sets.get(x)) {
        if (inputs) inputs->emplace_back(x, *s);
        met_cut = met_cut || (*s)->cut;
        return *s;
    }
    const Set none = Set::make({});
    if (inputs) inputs->emplace_back(x, none);
    sets.insert(x, none);
    if (x.tag == Atom::Cell || x.tag == Atom::Word || x.tag == Atom::Swapped) asked[x.v >> 8 & 0xFF].push_back(x);
    if (x.tag == Atom::Sym) {
        const Node n = ar.node(static_cast<E>(x.v));
        if (const auto f = on_stack_of(static_cast<E>(x.v))) {
            symbols_of[SYM | *f]++;
        } else if (n.op == Op::Concat) {
            for (const E half : {n.a, n.b}) symbols_of[ar.node(half).b]++;
        } else if (is_mem(n.b)) {
            symbols_of[n.b]++;
        }
    }
    wake(x);
    return none;
}

/// Returns whether the set changed.
bool Values::set(Atom x, const Set& s) {
    if (const Set* old = sets.get(x)) {
        if (old->same(s) || **old == *s) return false;
    }
    sets.insert(x, s);
    if (const auto* who = users.get(x)) {
        for (const Atom& u : *who) {
            if (u.tag != Atom::Question) wake(u);
        }
    }
    return true;
}

// ----- What symbols stand for -----------------------------------------------

/// Whether `e` is a register that a call leaves and that can also be something else, because the
/// call can return in a way that was not found.
bool Values::is_estimate(E e) const {
    const Node n = ar.node(e);
    return n.b < NREG && a.left_by_open_call(n);
}

/// Whether two symbols are the halves of one number: a register pair, or two bytes
/// next to each other on the stack.
bool Values::are_halves(E hi, E lo) const {
    const Node h = ar.node(hi), l = ar.node(lo);
    if (is_register_pair(h, l)) return true;
    if (h.op == Op::Init && l.op == Op::Init) return is_sym(h.a) && is_sym(l.a) && ar.follows(l.a & ~SYM, h.a & ~SYM);
    if (h.op != l.op || ar.frame_of(h) != ar.frame_of(l)) return false;
    if (h.op == Op::Load) return h.b == l.b && atom(hi) && atom(lo) && ar.follows(l.a, h.a);
    if ((h.op != Op::In && h.op != Op::Phi && h.op != Op::Out) || h.a != l.a) return false;
    if (is_sym(h.b) || is_sym(l.b)) return is_sym(h.b) && is_sym(l.b) && ar.follows(l.b & ~SYM, h.b & ~SYM);
    return is_mem(l.b) && h.b == l.b + 1 && are_words(l.b) && follows_paths(h) && follows_paths(l);
}

/// Whether what a cell holds is looked up along the paths that lead there, like a register,
/// and not among everything that is ever stored in it. For cells that only the code
/// on these paths can change.
bool Values::follows_paths(const Node& n) const {
    if (n.op == Op::Vol || is_sym(n.b)) return false;
    const uint16_t at = static_cast<uint16_t>(n.b);
    if (at < 0xC000 || (at >= 0xE000 && at < 0xFF80) || at == 0xFFFF) return false;
    if (n.op == Op::In && (a.f[n.a].kind.tag != Kind::Routine || a.f[n.a].callers.empty())) return false;
    const Key any = a.leads.banks.any(n.b);
    // Everything that is ever stored there is right as well, just more.
    if (sets.size() > MANY_SETS) {
        const uint32_t* symbols = symbols_of.get(n.b);
        if (symbols && *symbols > MAX_SYMBOLS) {
            less_exact.insert(n.b);
            return false;
        }
    }
    return any == n.b && a.handlers.write(a.leads.banks, n.b) == 0 && !a.leads.all.contains(any);
}

/// The symbol or symbol pair an expression node stands for, if any.
std::optional<Values::Atom> Values::atom(E e) const {
    const Node n = ar.node(e);
    switch (n.op) {
        case Op::In: case Op::Phi: case Op::Out: case Op::Vol:
            if (is_mem(n.b) && !follows_paths(n)) return Atom{Atom::Cell, a.leads.banks.any(n.b)};
            [[fallthrough]];
        case Op::Hw: return Atom{Atom::Sym, ar.frame_of(n) == 0 ? e : ar.in_frame_only(e, 0)};
        case Op::Init: return Atom{Atom::Sym, e};
        case Op::Long: return Atom{Atom::Tree, n.c};
        case Op::Load: {
            // The part of the stack that belongs to the caller. Below it is only
            // what earlier calls left there.
            const auto [base, off] = ar.base_offset(n.a);
            if (!base || off >= 0x8000) return std::nullopt;
            const Node b = ar.node(*base);
            if (b.op != Op::In || b.b != reg::SP) return std::nullopt;
            return Atom{Atom::Sym, ar.frame_of(n) == 0 ? e : ar.in_frame_only(e, 0)};
        }
        case Op::Concat: {
            const Node hi = ar.node(n.a), lo = ar.node(n.b);
            if (are_halves(n.a, n.b)) return Atom{Atom::Sym, ar.frame_of(hi) == 0 ? e : ar.in_frame_only(e, 0)};
            return word_of(hi, lo);
        }
        default: return std::nullopt;
    }
}

/// What two symbols are the halves of, if that is one number: a word in RAM or a long value.
std::optional<Values::Atom> Values::word_of(const Node& hi, const Node& lo) const {
    // What became too long is still one number, not two halves.
    if (hi.op == Op::Long && lo.op == Op::Long) {
        const Node high = ar.node(hi.c), low = ar.node(lo.c);
        if (high.op == Op::Hi && low.op == Op::Lo && high.a == low.a) return Atom{Atom::Tree, high.a};
    }
    if (!is_cell(hi) || !is_cell(lo)) return std::nullopt;
    const bool up = hi.b == lo.b + 1, down = lo.b == hi.b + 1;
    const Node& first = up ? lo : hi;
    if ((!up && !down) || !are_words(first.b)) return std::nullopt;
    const Atom word{up ? Atom::Word : Atom::Swapped, a.leads.banks.any(first.b)};
    // What the symbols of a handler or pointer hide is a word as well.
    Node one = first, two = up ? hi : lo;
    while (true) {
        if (a.can_be_mixed(words, one, two)) mix(word);
        if (one.op != Op::Vol || two.op != Op::Vol) break;
        const Node below = ar.node(one.a), above = ar.node(two.a);
        if (!is_cell(below) || !is_cell(above) || below.b != one.b || above.b != two.b) break;
        one = below, two = above;
    }
    return word;
}

std::vector<Values::Unknown> Values::atoms(std::span<const E> roots) const {
    FxSet<E> seen;
    std::vector<Unknown> found;
    std::vector<E> todo(roots.begin(), roots.end());
    // Halves of the same number: `h` and `l + 4` still belong together.
    std::vector<Unknown> pairs;
    const auto pair_up = [&](E high, E low) {
        if (ar.weight(high) > 40 || ar.weight(low) > 40) return;
        const auto lows = ar.symbols(low);
        for (const E h : ar.symbols(high)) {
            for (const E l : lows) {
                const auto both = are_halves(h, l)
                                      ? std::optional(Atom{Atom::Sym, ar.in_frame_only(ar.bin(Op::Concat, h, l), 0)})
                                      : word_of(ar.node(h), ar.node(l));
                if (both) pairs.push_back({*both, h, l, true});
            }
        }
    };
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        if (!seen.insert(e)) continue;
        const Node n = ar.node(e);
        const auto x = atom(e);
        if (x && n.op != Op::Concat) {
            found.push_back({*x, e});
            continue;
        }
        if (n.op == Op::Concat) pair_up(n.a, n.b);
        const int count = arity(n.op);
        if (count >= 1) todo.push_back(n.a);
        if (count >= 2) todo.push_back(n.b);
        if (count >= 3) todo.push_back(n.c);
    }
    std::vector<Unknown> out;
    FxSet<E> covered;
    for (const Unknown& p : pairs) {
        if (covered.contains(p.e) || covered.contains(p.low)) continue;
        covered.insert(p.e);
        covered.insert(p.low);
        out.push_back(p);
    }
    for (const Unknown& u : found) {
        if (!covered.contains(u.e)) out.push_back(u);
    }
    return out;
}

/// Alternatives for a register symbol or pair, with the conditions under which
/// each arises. Nothing if it is unknown.
std::optional<std::vector<Values::Def>> Values::sources(E e) {
    const Node n = ar.node(e);
    std::vector<Def> out;
    // Memory that has never been written holds garbage, which no program relies
    // on. So this adds nothing to what the program itself stores there.
    const Node start = n.op == Op::Concat ? ar.node(n.a) : n;
    if (start.op == Op::Init) {
        // At an address that is only known as a symbol it can have stored something under another
        // name, like what lies on the stack before a loop that moves the stack pointer.
        if (!is_sym(start.a)) return out;
        const E any_bank = ar.sym(Op::Hw, 0, 0, 0);
        const auto held = [&](Key k) { return ar.make_load(k & ~SYM, ar.bin(Op::Concat, any_bank, any_bank), SOMEWHERE); };
        out.push_back({n.op == Op::Concat ? ar.make(Op::Concat, held(start.a), held(ar.node(n.b).a)) : held(start.a), {}});
        return out;
    }
    // What a cell on the caller's stack holds, or any other at an address that
    // depends on the caller.
    const auto from_callers = [&](FuncId f, E addr, std::optional<E> below) {
        for (const SiteId x : a.f[f].callers) {
            const Site& site = a.sites[x];
            FxMap<E, E> memo;
            auto given = [&](E, const Node& s) -> std::optional<E> {
                if (s.op != Op::In || s.a != f || s.b == KEY_RET) return std::nullopt;
                return ar.eval(a.handed_over(site, s.b));
            };
            const E at = ar.subst(addr, memo, given);
            Log log;
            Env env = a.env(site.func, site.scope, site.loc, log);
            E v = ar.eval(site.state.read8(env, at));
            if (below) {
                const E low = ar.eval(site.state.read8(env, ar.subst(*below, memo, given)));
                v = ar.bin(Op::Concat, v, low);
            }
            out.push_back({v, site.conds});
        }
    };
    const bool pair = n.op == Op::Concat;
    const Node first = pair ? ar.node(n.a) : n;
    if (first.op == Op::Load) {
        from_callers(ar.node(*ar.base_offset(first.a).first).a, first.a,
                     pair ? std::optional(ar.node(n.b).a) : std::nullopt);
        return out;
    }
    std::vector<Key> keys{first.b};
    if (pair) keys.push_back(ar.node(n.b).b);
    if (first.op == Op::In && keys[0] == KEY_RET) {
        for (const SiteId x : a.f[first.a].callers) {
            Log log;
            Env env = a.env(a.sites[x].func, a.sites[x].scope, a.sites[x].loc, log);
            out.push_back({ar.eval(a.sites[x].state.top(env)), a.sites[x].conds});
        }
        return out;
    }
    if (is_sym(keys[0]) && first.op == Op::In) {
        from_callers(first.a, keys[0] & ~SYM, pair ? std::optional(keys[1] & ~SYM) : std::nullopt);
        return out;
    }
    if (keys[0] == KEY_RET) return std::nullopt;
    const auto add = [&](FuncId f, const State& st, const Conds& conds, bool back) {
        E v = a.value(f, st, keys[0]);
        if (pair) {
            const E low = a.value(f, st, keys[1]);
            v = ar.bin(Op::Concat, v, low);
        }
        out.push_back({v, conds, back});
    };
    switch (first.op) {
        case Op::Phi: {
            const Scope& s = a.sc[first.a];
            for (const ScopeId p : s.parents) {
                const bool back = s.loop && s.loop->body.contains(p);
                for (const Edge& x : a.sc[p].succ) {
                    if (x.to == first.a && (s.dead || !x.dead)) add(s.func, x.state, x.conds, back);
                }
            }
            if (a.at_entry(s)) add(s.func, a.f[s.func].init, {}, false);
            break;
        }
        case Op::Vol: {
            // A register that an interrupt handler does not restore, or that a call may leave with
            // something else. In that case it is an estimate: see `spread`.
            if (keys[0] >= NREG || pair) return std::nullopt;
            out.push_back({first.a, {}});
            for (const E v : a.also_stored(keys[0], first.c)) out.push_back({ar.eval(v), {}});
            break;
        }
        case Op::In: {
            const Func& func = a.f[first.a];
            if (func.kind.tag == Kind::Interrupt) {
                for (const auto& [id, r] : a.waiting()) add(id, State{r, {}}, {}, false);
                if (out.empty()) return std::nullopt;
            } else if (func.kind.tag != Kind::Routine) {
                return std::nullopt;
            } else {
                for (const SiteId x : func.callers) {
                    if (is_mem(keys[0])) {
                        // Something may have changed it since the caller put it there.
                        E v = ar.eval(a.handed_over(a.sites[x], keys[0]));
                        if (pair) v = ar.bin(Op::Concat, v, ar.eval(a.handed_over(a.sites[x], keys[1])));
                        out.push_back({v, a.sites[x].conds});
                    } else {
                        add(a.sites[x].func, a.sites[x].state, a.sites[x].conds, false);
                    }
                }
            }
            break;
        }
        case Op::Out:
            for (const FuncId g : a.sites[first.a].callees) {
                // What held when it returned narrows things down: a routine that
                // looks for the end of a text returns with an address there.
                const Scope& exit = a.sc[a.f[g].exit];
                const bool cell = is_mem(keys[0]) || is_sym(keys[0]);
                Conds conds = exit.entry && !cell ? exit.conds : Conds{};
                if (auto st = cell ? a.outcome(first.a, g, Analyzer::Results::Apart)
                                              : a.registers_after(first.a, g, keys, conds)) {
                    add(a.sites[first.a].func, *st, conds, false);
                }
            }
            break;
        default: return std::nullopt;
    }
    return out;
}

/// The stack pointer that the address of what `e` stands for is relative to, if it is one
/// that a routine was entered with.
std::optional<E> Values::on_stack_of(E e) const {
    Node n = ar.node(e);
    if (n.op == Op::Concat) n = ar.node(n.a);
    if (n.op != Op::Load && !is_sym(n.b)) return std::nullopt;
    const auto base = ar.base_offset(n.op == Op::Load ? n.a : static_cast<E>(n.b & ~SYM)).first;
    if (!base) return std::nullopt;
    const Node b = ar.node(*base);
    return b.op == Op::In && b.b == reg::SP ? base : std::nullopt;
}

/// The same as `sources`, remembered. Null if it is unknown.
const std::vector<Values::Def>* Values::defs_of(Atom x) {
    if (const auto* known = defs.get(x)) return known;
    if (sets.size() > MANY_SETS) {
        const auto f = on_stack_of(static_cast<E>(x.v));
        const uint32_t* symbols = f ? symbols_of.get(SYM | *f) : nullptr;
        if (symbols && *symbols > MAX_ON_STACK) {
            less_exact.insert(SYM | *f);
            return nullptr;
        }
    }
    auto d = sources(static_cast<E>(x.v));
    if (!d) return nullptr;
    defs.insert(x, std::move(*d));
    return defs.get(x);
}

Values::Values(Analyzer& analyzer, const Stores& stores) : a(analyzer), ar(analyzer.ar), words(analyzer.words()) {
    // Banks are not told apart here.
    const auto without_banks = [&](auto& map) {
        std::remove_reference_t<decltype(map)> now;
        for (auto& [k, list] : map) {
            auto& all = now[a.leads.banks.any(k)];
            all.insert(all.end(), list.begin(), list.end());
        }
        map = std::move(now);
    };
    if (a.leads.banks.cart != 0 || a.leads.banks.work != 0) {
        without_banks(words.together);
        without_banks(words.without_next);
        without_banks(words.without_previous);
    }
    for (const auto& [k, vals] : stores) {
        std::vector<Def>& d = defs[{Atom::Cell, a.leads.banks.any(k)}];
        for (const E e : vals) d.push_back({e, {}});
    }
    // What these loops store is known already, unless it was something else than
    // numbers.
    FxSet<ScopeId> ran;
    for (const Scope& s : a.sc) {
        if (s.loop && s.loop->fixed && !s.loop->fixed->stored_unknown) ran.insert_all(s.loop->body);
    }
    for (const ScopeId s : a.live_scopes()) {
        const Scope& sc = a.sc[s];
        if (sc.dead) continue;
        if (ran.contains(s)) continue;
        const auto add = [&](E addr, E val, bool lower, bool upper, uint8_t exposed) {
            Pointer p{addr, val, sc.conds, lower, upper, exposed};
            if (contains(pointers, p)) return;
            pointers.push_back(std::move(p));
            stored_in.push_back(s);
        };
        const auto& wild = sc.wild_values;
        const auto pairs = a.wild_pairs(s);
        FxSet<E> lower, upper;
        for (const auto& p : pairs) {
            lower.insert(wild[p.low].first);
            upper.insert(wild[p.high].first);
        }
        for (const auto& [addr, val] : wild) add(addr, ar.eval(val), lower.contains(addr), upper.contains(addr), 0);
        for (const auto& p : pairs) {
            if (p.over) continue;
            const E w = ar.make(Op::Concat, wild[p.high].second, wild[p.low].second);
            add(wild[p.low].first, ar.eval(w), false, false, p.exposed);
        }
    }
    for (size_t n = 0; n < pointers.size(); n++) wake({Atom::Pointer, n});
    const auto note_low_byte = [&](E addr) {
        const auto base = ar.base_offset(addr).first;
        if (!base || ar.node(*base).op != Op::Concat || atom(*base)) return;
        // The last page has the registers of the hardware and `IE`, so there it matters most. On a page
        // of work RAM, an index without a limit is recognized because it can be all of the page (see
        // `only_in_general`). If it was followed in steps, it would look like something that is known.
        constexpr uint16_t LAST_PAGE = 0xFF;
        const auto page = ar.as_const(ar.node(*base).a);
        if (page && *page != LAST_PAGE) return;
        low_bytes.insert_all(ar.symbols(ar.node(*base).b));
    };
    for (const ScopeId s : a.live_scopes()) {
        for (const auto* list : {&a.sc[s].wild, &a.sc[s].wild_reads}) {
            for (const auto& [_, addr] : *list) note_low_byte(addr);
        }
        for (const Settled& x : a.sc[s].settled) note_low_byte(x.addr);
    }
    // The number as a whole. When only one half is stored, the other stays. Two cells can also be a
    // word only because one is stored there through a pointer.
    FxSet<Key> places;
    for (const auto& [k, _] : words.together) places.insert(k);
    for (const auto& [k, _] : words.without_next) places.insert(k);
    for (const auto& [k, _] : words.without_previous) places.insert(k - 1);
    for (const Key k : places) {
        const E low = ar.sym(Op::Vol, ar.k(0), k, SOMEWHERE);
        const E high = ar.sym(Op::Vol, ar.k(0), k + 1, SOMEWHERE);
        std::vector<Def> word, swapped;
        const auto add = [&](E first, E second) {
            word.push_back({ar.bin(Op::Concat, second, first), {}});
            swapped.push_back({ar.bin(Op::Concat, first, second), {}});
        };
        if (const auto* v = words.together.get(k)) {
            for (const auto& [first, second] : *v) add(first, second);
        }
        if (const auto* v = words.without_next.get(k)) {
            for (const E e : *v) add(e, high);
        }
        if (const auto* v = words.without_previous.get(k + 1)) {
            for (const E e : *v) add(low, e);
        }
        defs.insert({Atom::Word, k}, std::move(word));
        defs.insert({Atom::Swapped, k}, std::move(swapped));
    }
}

// ----- Loops ----------------------------------------------------------------

/// The scope whose symbol `e` is, if a loop starts there.
std::optional<ScopeId> Values::loop_of(E e) const {
    Node n = ar.node(e);
    if (n.op == Op::Concat) n = ar.node(n.a);
    if (n.op != Op::Phi || !a.sc[n.a].loop) return std::nullopt;
    return n.a;
}

/// The most rounds that the loop at `h` can run. Each way back to its start has
/// to have a counter: something that changes by the same amount every time until
/// a condition fails. With `dec b; jr nz` followed by `dec c; jr nz` there are two
/// ways back, and `c` counts how often `b` starts over.
std::optional<uint32_t> Values::rounds(ScopeId h, Atom user) {
    const Scope& s = a.sc[h];
    if (!s.loop) return std::nullopt;
    std::vector<const Edge*> back;
    for (const ScopeId p : s.parents) {
        if (!s.loop->body.contains(p)) continue;
        for (const Edge& e : a.sc[p].succ) {
            if (e.to == h && (s.dead || !e.dead)) back.push_back(&e);
        }
    }
    if (back.empty() || back.size() > 8) return std::nullopt;
    // What each way back does to a register, cell or pair of this loop.
    const auto change = [&](const Edge& e, E counter) -> std::optional<uint16_t> {
        const Node n = ar.node(counter);
        const bool pair = n.op == Op::Concat;
        E v = a.value(s.func, e.state, ar.node(pair ? n.a : counter).b);
        if (pair) {
            const E low = a.value(s.func, e.state, ar.node(n.b).b);
            v = ar.bin(Op::Concat, v, low);
        }
        if (v == counter) return uint16_t{0};
        const Node x = ar.node(v);
        return x.op == (pair ? Op::Add16 : Op::Add) && x.a == counter ? ar.as_const(x.b) : std::nullopt;
    };
    struct Counter {
        E e;
        uint16_t step;
        /// The ways back that it counts, and under which conditions they are taken.
        std::vector<size_t> edges;
        std::vector<Conds> tests;
    };
    std::vector<Counter> counters;
    for (size_t i = 0; i < back.size(); i++) {
        for (const auto& [test, _] : back[i]->conds) {
            // What is read from ROM depends on the address only.
            const auto needs_of = [&](E e) {
                auto list = ar.symbols(e);
                std::erase_if(list, [&](E y) { return ar.node(y).op == Op::Load; });
                return list;
            };
            const auto syms = needs_of(test);
            if (syms.empty() || syms.size() > 2) continue;
            const Node n = ar.node(syms[0]);
            if (n.op != Op::Phi || n.a != h) continue;
            E counter = syms[0];
            if (syms.size() == 2) {
                const bool ordered = n.b < ar.node(syms[1]).b;
                const E hi = syms[ordered ? 0 : 1], lo = syms[ordered ? 1 : 0];
                if (!is_register_pair(ar.node(hi), ar.node(lo))) continue;
                counter = ar.bin(Op::Concat, hi, lo);
            }
            const auto step = change(*back[i], counter);
            if (!step || *step == 0) continue;
            Conds mine;
            for (const auto& c : back[i]->conds) {
                const auto needs = needs_of(c.first);
                const bool only = std::all_of(needs.begin(), needs.end(), [&](E y) { return contains(syms, y); });
                if (only) mine.push_back(c);
            }
            const auto known = std::find_if(counters.begin(), counters.end(),
                                            [&](const Counter& c) { return c.e == counter && c.step == *step; });
            if (known == counters.end()) {
                counters.push_back({counter, *step, {i}, {std::move(mine)}});
            } else if (!contains(known->edges, i)) {
                known->edges.push_back(i);
                known->tests.push_back(std::move(mine));
            }
        }
    }
    // Ways back that have been counted, one bit for each.
    uint32_t counted = 0;
    const uint32_t all_ways = (1u << back.size()) - 1;
    // Rounds from a certain start by the ways not counted yet, or 0 if it never
    // ends.
    const auto runs = [&](const Counter& c, uint16_t start) -> uint32_t {
        const Node n = ar.node(c.e);
        const bool pair = n.op == Op::Concat;
        const uint32_t limit = pair ? 0x10000 : 0x100;
        // A list in ROM that goes on for longer than this has no end.
        bool reads = false;
        for (const Conds& t : c.tests) {
            for (const auto& y : t) {
                for (const E e : ar.symbols(y.first)) reads = reads || ar.node(e).op == Op::Load;
            }
        }
        const uint32_t most = reads ? std::min(limit, 0x1000u) : limit;
        uint32_t x = start;
        for (uint32_t count = 1; count <= most; count++) {
            const std::array<Pin, 2> env = {Pin{pair ? n.a : c.e, static_cast<uint16_t>(pair ? x >> 8 : x)},
                                            Pin{pair ? n.b : c.e, static_cast<uint16_t>(x & 0xFF)}};
            bool on = false;
            for (size_t n_test = 0; n_test < c.tests.size() && !on; n_test++) {
                if ((counted >> c.edges[n_test] & 1) != 0) continue;
                const Conds& t = c.tests[n_test];
                on = std::all_of(t.begin(), t.end(), [&](const auto& y) {
                    const auto v = ar.eval_env(y.first, env);
                    return !v || (*v == 1) == y.second;
                });
            }
            work += c.tests.size();
            if (!on) return count;
            x = (x + c.step) & (limit - 1);
        }
        return 0;
    };
    const auto most_from = [&](const Counter& c, const Ranges& start) -> uint32_t {
        std::vector<uint16_t> tries;
        // Of many values, the extremes decide.
        if (start.size() <= 256) {
            tries = start.list();
        } else {
            tries = {start.min(), start.max()};
        }
        if (tries.empty()) pending = true;
        uint32_t most = 0;
        for (const uint16_t v : tries) {
            const std::pair key{c.e, static_cast<E>(v | counted << 16)};
            const uint32_t* known = rounds_from.get(key);
            const uint32_t n = known ? *known : runs(c, v);
            if (!known) rounds_from.insert(key, n);
            if (n == 0) return 0;
            most = std::max(most, n);
        }
        return most;
    };
    const auto start_of = [&](const Counter& c) {
        Ranges start;
        if (const auto* all = defs_of({Atom::Sym, c.e})) {
            for (const Def& d : std::vector<Def>(*all)) {
                if (!d.back) start.merge(*value_set(user, d.e, d.conds));
            }
        }
        return start;
    };
    // One counter for every way back.
    uint32_t best = 0;
    for (const Counter& c : counters) {
        if (c.edges.size() != back.size()) continue;
        const uint32_t n = most_from(c, start_of(c));
        if (n > 0 && (best == 0 || n < best)) best = n;
    }
    if (best > 0) return best;
    // Or one inside the other. The outermost counter is one that the other ways
    // back leave alone; the ones inside start over each time it changes.
    const Ranges any = Ranges::all(8);
    uint64_t product = 1;
    while (counted != all_ways) {
        const bool outermost = counted == 0;
        uint32_t found = 0;
        for (const Counter& c : counters) {
            uint32_t mine = 0;
            for (const size_t i : c.edges) mine |= 1u << i;
            mine &= ~counted;
            if (mine == 0 || (!outermost && ar.node(c.e).op == Op::Concat)) continue;
            bool alone = true;
            for (size_t i = 0; i < back.size() && alone; i++) {
                if (((counted | mine) >> i & 1) == 0) alone = change(*back[i], c.e) == uint16_t{0};
            }
            found = alone ? most_from(c, outermost ? start_of(c) : any) : 0;
            if (found == 0) continue;
            counted |= mine;
            break;
        }
        if (found == 0) return std::nullopt;
        product = std::min<uint64_t>(product * found, 0x10000);
    }
    return static_cast<uint32_t>(product);
}

/// How far `e` is from the pair `from`, if it was made by adding to it. `loops` are
/// the loops being followed, the innermost last. Coming by an outer one again means
/// that they lead into each other, and following them would never end.
std::optional<Values::Shift> Values::shift(E e, E from, Atom user, std::vector<E>& path, std::vector<E>& loops) {
    if (e == from) return Shift{0, 0};
    if (path.size() > 16 || contains(path, e) || contains(loops, e)) return std::nullopt;
    const Node n = ar.node(e);
    if (n.op == Op::Add16) {
        const auto x = shift(n.a, from, user, path, loops);
        if (!x) return std::nullopt;
        if (const auto k = ar.as_const(n.b)) {
            const int64_t by = static_cast<int16_t>(*k);
            return Shift{x->first + by, x->second + by};
        }
        const Set by = value_set(user, n.b, {});
        if (by->empty()) pending = true;
        if (by->empty() || by->max() >= 0x8000) return std::nullopt;
        return Shift{x->first + by->min(), x->second + by->max()};
    }
    const bool symbols = n.op == Op::Concat && are_halves(n.a, n.b);
    if (!symbols || ar.node(n.a).op == Op::In || ar.node(n.a).op == Op::Load) {
        return std::nullopt;
    }
    const auto* known = defs_of({Atom::Sym, e});
    if (!known) return std::nullopt;
    const std::vector<Def> all = *known;
    path.push_back(e);
    std::optional<Shift> outside, round;
    bool regular = true;
    const auto widen = [](std::optional<Shift>& to, Shift by) {
        to = to ? Shift{std::min(to->first, by.first), std::max(to->second, by.second)} : by;
    };
    for (const Def& d : all) {
        if (d.back) continue;
        const auto x = shift(d.e, from, user, path, loops);
        regular = regular && x;
        if (!regular) break;
        widen(outside, *x);
    }
    for (const Def& d : all) {
        if (!d.back || !regular) continue;
        std::vector<E> inner;
        loops.push_back(e);
        const auto x = loops.size() <= 16 ? shift(d.e, e, user, inner, loops) : std::nullopt;
        loops.pop_back();
        regular = x.has_value();
        if (x) widen(round, *x);
    }
    path.pop_back();
    if (!regular || !outside) return std::nullopt;
    if (round && *round != Shift{0, 0}) {
        const auto n_rounds = rounds(*loop_of(e), user);
        if (!n_rounds) return std::nullopt;
        const int64_t more = int64_t{*n_rounds} - 1;
        outside->first += std::min<int64_t>(0, round->first * more);
        outside->second += std::max<int64_t>(0, round->second * more);
    }
    return outside;
}

/// All values of a loop's own symbol, given the ones it starts with.
std::optional<Ranges> Values::around_loop(Atom x, E e, const std::vector<Def>& all, const Ranges& start) {
    pending = false;
    const auto h = loop_of(e);
    // If a larger loop leads to every way in, there is nothing to wait for.
    if (start.empty()) pending = std::any_of(all.begin(), all.end(), [](const Def& d) { return !d.back; });
    if (!h || start.empty() || ar.bits(e) <= 8) return std::nullopt;
    std::optional<Shift> round;
    for (const Def& d : all) {
        if (!d.back) continue;
        std::vector<E> path, loops{e};
        const auto by = shift(d.e, e, x, path, loops);
        if (!by) return std::nullopt;
        round = round ? Shift{std::min(round->first, by->first), std::max(round->second, by->second)} : *by;
    }
    if (!round || *round == Shift{0, 0}) return start;
    const auto n = rounds(*h, x);
    if (!n) return std::nullopt;
    const int64_t more = int64_t{*n} - 1;
    std::vector<std::pair<uint32_t, uint32_t>> runs;
    const auto add = [&](int64_t first, int64_t last) {
        if (first < 0) first += 0x10000, last += 0x10000;
        if (first >= 0) runs.emplace_back(static_cast<uint32_t>(first), static_cast<uint32_t>(last));
        return first >= 0;
    };
    const bool regular = round->first == round->second && (round->first < -1 || round->first > 1);
    for (const auto& r : start.runs()) {
        if (regular && more <= static_cast<int64_t>(MAX_SET)) {
            for (int64_t i = 0; i <= more; i++) {
                if (!add(r.first + i * round->first, r.last + i * round->first)) return std::nullopt;
            }
        } else if (!add(r.first + std::min<int64_t>(0, round->first * more),
                        r.last + std::max<int64_t>(0, round->second * more))) {
            return std::nullopt;
        }
    }
    Ranges out;
    out.add_all(std::move(runs));
    if (round->first == round->second) {
        // All of them are a multiple of the step apart from where they started.
        const Common from = start.common().low();
        const uint16_t mask = static_cast<uint16_t>(from.mask & ((round->first & -round->first) - 1));
        out.restrict_to({mask, static_cast<uint16_t>(from.bits & mask)});
    }
    out.estimated = start.estimated;
    out.cut = start.cut;
    return out;
}

/// Whether anything is known to give this a value, even if it has none yet.
bool Values::may_have_values(Atom x) {
    if (x.tag == Atom::Sym) {
        const auto* d = defs_of(x);
        return d && !d->empty();
    }
    const auto* d = defs.get(x);
    return d && !d->empty();
}

/// All values of a loop's own symbol, found by going through the loop with numbers.
/// This is for loops that `around_loop` cannot do: with several tests, other loops
/// inside, or uneven steps. Nothing if the symbol depends on something unknown, or
/// if there is too much to go through.
std::optional<Ranges> Values::through_loop(Atom x, E e) {
    const auto h = loop_of(e);
    if (!h || loop_work > MAX_LOOP_WORK) return std::nullopt;
    if (const Rounds* known = gone_through.get(e)) {
        const bool same = known->waited == waited.contains(x) && std::all_of(known->from.begin(), known->from.end(), [&](const auto& y) {
            const Set* now = sets.get(y.first);
            return now && now->same(y.second);
        });
        if (same) {
            for (const auto& [y, _] : known->from) users[y].insert(x);
            if (inputs) inputs->insert(inputs->end(), known->from.begin(), known->from.end());
            pending = pending || known->pending;
            met_cut = met_cut || (known->value && known->value->cut);
            return known->value;
        }
    }
    Rounds now;
    auto* const outer = std::exchange(inputs, &now.from);
    const bool before = std::exchange(pending, false);
    bool too_long = false;
    const bool met = std::exchange(met_cut, false);
    now.value = every_round(x, e, *h, too_long);
    if (now.value) now.value->cut = met_cut;
    met_cut = met_cut || met;
    if (const Rounds* known = gone_through.get(e)) now.too_long = known->too_long;
    now.too_long += too_long;
    now.pending = pending;
    now.waited = waited.contains(x);
    pending = pending || before;
    inputs = outer;
    if (outer) outer->insert(outer->end(), now.from.begin(), now.from.end());
    auto result = now.value;
    gone_through.insert(e, std::move(now));
    return result;
}

std::optional<Ranges> Values::every_round(Atom x, E e, ScopeId h, bool& too_long) {
    const Scope& top = a.sc[h];
    const FlatSet<ScopeId>& body = top.loop->body;
    // The ways through the loop, from scope to scope.
    struct Way {
        ScopeId from, to;
        const Edge* edge;
        /// What the symbols of `to` become.
        std::vector<std::pair<size_t, E>> becomes;
        /// Conditions, and what they depend on apart from the symbols followed.
        Conds conds;
        std::vector<std::pair<Unknown, Set>> others;
        /// The same as steps. For everything else that is known there are the
        /// conditions that depend on it, and its place among the numbers.
        struct Other {
            Tests tests;
            size_t at;
            bool pair;
            std::vector<uint16_t> values;
        };
        std::optional<Tests> tests;
        std::vector<Other> more;
        std::optional<Steps> steps;
        std::vector<size_t> results;
    };
    std::vector<Way> ways;
    std::vector<const Edge*> entries;
    for (const ScopeId s : body) {
        const Scope& to = a.sc[s];
        if (s != h && a.at_entry(to)) return std::nullopt;
        for (const ScopeId p : to.parents) {
            for (const Edge& edge : a.sc[p].succ) {
                if (edge.to != s || (edge.dead && !to.dead)) continue;
                if (body.contains(p)) {
                    ways.push_back({p, s, &edge, {}, {}, {}, {}, {}, {}, {}});
                } else if (s == h) {
                    entries.push_back(&edge);
                } else {
                    return std::nullopt;  // another way in
                }
            }
        }
    }
    if (ways.size() > MAX_WAYS) return std::nullopt;
    // Follow the symbol, what it is made from, and what is tested on the way.
    std::vector<E> followed;
    const auto follow = [&](E s) {
        const Node n = ar.node(s);
        if (n.op == Op::Phi && body.contains(n.a) && !contains(followed, s)) followed.push_back(s);
    };
    const Node n = ar.node(e);
    const std::vector<E> wanted = n.op == Op::Concat ? std::vector<E>{n.a, n.b} : std::vector<E>{e};
    for (const E s : wanted) follow(s);
    for (Way& w : ways) {
        for (const auto& c : w.edge->conds) {
            if (ar.weight(c.first) > MAX_PIECE) continue;
            w.conds.push_back(c);
            for (const E s : ar.symbols(c.first)) follow(s);
        }
    }
    std::vector<E> trees;
    for (size_t i = 0; i < followed.size(); i++) {
        if (followed.size() > MAX_FOLLOWED) return std::nullopt;
        const Node s = ar.node(followed[i]);
        for (Way& w : ways) {
            if (w.to != s.a) continue;
            const E tree = a.value(top.func, w.edge->state, s.b);
            w.becomes.emplace_back(i, tree);
            trees.push_back(tree);
            for (const E y : ar.symbols(tree)) follow(y);
        }
    }
    const auto is_followed = [&](const Unknown& y) { return contains(followed, y.e) || (y.pair && contains(followed, y.low)); };
    // The set of something else, if it is known well enough to go through it.
    const auto known_set = [&](Atom y, size_t most) -> std::optional<Set> {
        const Set s = get(y, x);
        if (s->empty() && (waited.contains(x) || !may_have_values(y))) return std::nullopt;
        if (s->empty()) pending = true;
        if (s->estimated || s->size() > most) return std::nullopt;
        return s;
    };
    for (Way& w : ways) {
        std::vector<E> tests;
        for (const auto& c : w.conds) tests.push_back(c.first);
        for (const Unknown& y : atoms(tests)) {
            if (is_followed(y)) continue;
            if (const auto s = known_set(y.atom, MAX_SET)) w.others.emplace_back(y, *s);
        }
    }
    // Numbers for all that is followed, then for what stays the same in the loop.
    using Numbers = std::vector<int32_t>;
    struct Choice {
        size_t at;
        std::optional<size_t> low;
        std::vector<uint16_t> values;
    };
    std::vector<E> names = followed;
    std::vector<Choice> fixed;
    for (const Unknown& y : atoms(trees)) {
        if (is_followed(y)) continue;
        const Node s = ar.node(y.e);
        const bool stays = s.op == Op::In || (s.op == Op::Phi && !body.contains(s.a)) ||
                           (s.op == Op::Out && !body.contains(a.sites[s.a].scope));
        if (!stays) continue;
        const auto its = known_set(y.atom, MAX_STARTS);
        if (!its) continue;
        Choice c{names.size(), std::nullopt, (*its)->list()};
        names.push_back(y.e);
        if (y.pair) {
            c.low = names.size();
            names.push_back(y.low);
        }
        fixed.push_back(std::move(c));
    }
    // Then two places for anything else a condition depends on.
    std::vector<std::vector<E>> given;
    given.reserve(1 + ways.size() * MAX_FOLLOWED);
    given.push_back(names);
    for (Way& w : ways) {
        w.tests.emplace(ar, given[0]);
        for (const auto& c : w.conds) w.tests->add(c.first, c.second, contains(top.conds, c));
        for (const auto& [y, its] : w.others) {
            if (given.size() == given.capacity()) return std::nullopt;
            auto& mine = given.emplace_back(names);
            mine.push_back(y.e);
            mine.push_back(y.pair ? y.low : y.e);
            Way::Other o{Tests(ar, mine), names.size(), y.pair, its->list()};
            for (const auto& [c, want] : w.conds) {
                const auto needs = ar.symbols(c);
                if (contains(needs, y.e) || (y.pair && contains(needs, y.low))) o.tests.add(c, want);
            }
            w.more.push_back(std::move(o));
        }
        w.steps.emplace(ar, given[0]);
        for (const auto& [_, tree] : w.becomes) w.results.push_back(w.steps->add(tree));
    }
    struct Hash {
        size_t operator()(const std::pair<ScopeId, Numbers>& s) const {
            Fx fx;
            fx.add(s.first);
            for (const int32_t v : s.second) fx.add(static_cast<uint32_t>(v));
            return static_cast<size_t>(fx.finish());
        }
    };
    std::unordered_set<std::pair<ScopeId, Numbers>, Hash> seen;
    std::vector<std::pair<ScopeId, Numbers>> todo;
    std::vector<uint16_t> found;
    // A loop that depends on something unknown could go on through all of memory.
    // Then it is not known how far it goes.
    bool open = false;
    uint16_t home_areas = 0, areas = 0;
    const auto lost = [&] { return open && wanted.size() == 2 && (areas & ~home_areas) != 0; };
    const auto arrive = [&](ScopeId s, Numbers now) {
        if (s == h) {
            // What the scopes further on found out in the last round is over.
            uint32_t value = 0;
            for (size_t i = 0; i < followed.size(); i++) {
                if (ar.node(followed[i]).a != h) now[i] = UNKNOWN;
            }
            for (const E y : wanted) {
                const auto i = static_cast<size_t>(std::find(followed.begin(), followed.end(), y) - followed.begin());
                if (now[i] == UNKNOWN) return false;
                value = value << 8 | static_cast<uint32_t>(now[i]);
            }
            found.push_back(static_cast<uint16_t>(value));
            areas = static_cast<uint16_t>(areas | Ranges(found.back()).areas());
        }
        auto [at, fresh] = seen.emplace(s, std::move(now));
        if (fresh) todo.push_back(*at);
        return true;
    };
    // Every way to start.
    const auto start = [&](const State& st, const Conds& conds) {
        std::vector<Choice> choices = fixed;
        for (size_t i = 0; i < followed.size(); i++) {
            const Node s = ar.node(followed[i]);
            if (s.a != h) continue;
            // The halves of a number have to stay together.
            std::optional<size_t> low;
            bool done = false;
            for (size_t k = 0; k < followed.size(); k++) {
                if (ar.node(followed[k]).a != h) continue;
                if (are_halves(followed[i], followed[k])) low = k;
                done = done || are_halves(followed[k], followed[i]);
            }
            if (done) continue;
            E tree = a.value(top.func, st, s.b);
            if (low) {
                const E second = a.value(top.func, st, ar.node(followed[*low]).b);
                tree = ar.bin(Op::Concat, tree, second);
            }
            const Set its = value_set(x, tree, conds);
            const bool needed = contains(wanted, followed[i]);
            if (its->empty()) pending = true;
            if (its->empty() && needed) return true;
            if (its->empty() || its->estimated || its->size() > MAX_STARTS) {
                if (needed) return false;
                continue;
            }
            choices.push_back({i, low, its->list()});
        }
        size_t product = 1;
        while (true) {
            product = 1;
            for (const Choice& c : choices) product = times(product, c.values.size());
            if (product <= MAX_STARTS) break;
            // Do without the numbers for something that is only tested.
            auto most = choices.end();
            for (auto c = choices.begin(); c != choices.end(); ++c) {
                if (c->at >= followed.size() || contains(wanted, followed[c->at])) continue;
                if (most == choices.end() || c->values.size() > most->values.size()) most = c;
            }
            if (most == choices.end()) return false;
            choices.erase(most);
        }
        for (size_t k = 0; k < product; k++) {
            Numbers now(names.size(), UNKNOWN);
            size_t rest = k;
            for (const Choice& c : choices) {
                const uint16_t v = c.values[rest % c.values.size()];
                rest /= c.values.size();
                now[c.at] = c.low ? v >> 8 : v;
                if (c.low) now[*c.low] = v & 0xFF;
            }
            if (!arrive(h, std::move(now))) return false;
        }
        return true;
    };
    for (const Edge* edge : entries) {
        if (!start(edge->state, edge->conds)) return std::nullopt;
    }
    if (a.at_entry(top) && !start(a.f[top.func].init, {})) return std::nullopt;
    home_areas = areas;
    size_t taken = 0;
    Numbers scratch, more;
    while (!todo.empty()) {
        if (lost()) return std::nullopt;
        const auto [here, now] = std::move(todo.back());
        todo.pop_back();
        for (const Way& w : ways) {
            if (w.from != here) continue;
            if (++taken > MAX_TAKEN) {
                too_long = true;
                return std::nullopt;
            }
            loop_work += w.tests->size() + w.steps->size();
            bool unsure = false;
            if (!w.tests->pass(now, scratch, unsure)) continue;
            // Some value of everything else has to allow it as well.
            const bool fits = std::all_of(w.more.begin(), w.more.end(), [&](const Way::Other& o) {
                more = now;
                more.resize(o.at + 2);
                return std::any_of(o.values.begin(), o.values.end(), [&](uint16_t v) {
                    loop_work += o.tests.size();
                    more[o.at] = o.pair ? v >> 8 : v;
                    more[o.at + 1] = o.pair ? v & 0xFF : v;
                    bool ignored = false;
                    return o.tests.pass(more, scratch, ignored);
                });
            });
            if (!fits) continue;
            open = open || unsure;
            Numbers next = now;
            w.steps->run(0, w.steps->size(), now, scratch);
            for (size_t i = 0; i < w.results.size(); i++) next[w.becomes[i].first] = scratch[w.results[i]];
            if (!arrive(w.to, std::move(next))) return std::nullopt;
        }
    }
    if (lost()) return std::nullopt;
    return Ranges::of(std::move(found));
}

// ----- Evaluation -----------------------------------------------------------

/// Whether a store to these addresses can hit the cell at `cell`, which is the first one it has.
/// Most of work RAM has two, and the RAM of an MBC2 sixteen.
bool Values::leads_to(const Ranges& addresses, uint16_t cell) const {
    if (addresses.contains(cell)) return true;
    if (cell >= 0xC000 && cell < 0xDE00) {
        return addresses.contains(static_cast<uint16_t>(cell + Rom::ECHO)) && !addresses.leaves_work_ram();
    }
    if (addresses.empty() || !a.rom->keeps_half(cell)) return false;
    const uint16_t last = std::min<uint16_t>(addresses.max(), 0xBFFF);
    for (uint32_t at = cell + Rom::HALF_CELLS; at <= last; at += Rom::HALF_CELLS) {
        if (addresses.contains(static_cast<uint16_t>(at))) return true;
    }
    return false;
}

/// Stores through pointers that change only one half of a word. The other one stays. A word
/// can do that, too, if it is stored one cell before or after this one.
Ranges Values::changed_halves(Atom word) {
    Ranges out;
    const uint16_t first = static_cast<uint16_t>(word.v);
    const auto either = [&](uint16_t at, bool second) {
        // Many pointers can reach the same cell, so first everything that they store there.
        Ranges stored;
        for (const uint32_t p : landing[at >> 8]) {
            if (stored.size() == 0x100) break;
            const E val = pointers[p].val;
            const Set to = *sets.get({Atom::Pointer, p});
            if ((second ? pointers[p].upper : pointers[p].lower) || ar.bits(val) > 8 || !to->few() || !leads_to(*to, at)) continue;
            // Each in a turn of its own: until then, some pointers turn out to reach too much.
            stored.merge(*(ar.as_const(val) ? value_set(word, val, {}) : get(atom(val).value_or(Atom{Atom::Tree, val}), word)));
        }
        if (stored.empty()) return;
        const Set other = get({Atom::Cell, word.v + (second ? 0 : 1)}, word);
        const bool high = second == (word.tag == Atom::Word);
        const Ranges& above = high ? stored : *other;
        const Ranges& below = high ? *other : stored;
        std::vector<std::pair<uint32_t, uint32_t>> runs;
        for (const uint32_t h : above.list()) {
            for (const auto& l : below.runs()) runs.emplace_back(h << 8 | l.first, h << 8 | l.last);
        }
        work += runs.size();
        Ranges both;
        both.add_all(std::move(runs));
        const Common h = above.common(), l = below.common();
        both.restrict_to({static_cast<uint16_t>(h.mask << 8 | (l.mask & 0xFF)), static_cast<uint16_t>(h.bits << 8 | (l.bits & 0xFF))});
        both.estimated = stored.estimated || other->estimated;
        out.merge(both);
    };
    either(first, false);
    either(static_cast<uint16_t>(first + 1), true);
    return out;
}

/// All that an address can be if only its low byte is unknown and the high one is a number.
std::optional<Ranges> Values::page_of(E addr) const {
    const auto [base, off] = ar.base_offset(addr);
    const Node n = base ? ar.node(*base) : Node{};
    const auto high = base && n.op == Op::Concat ? ar.as_const(n.a) : std::nullopt;
    const uint32_t first = (uint32_t{high.value_or(0)} << 8) + off;
    if (!high || first > 0xFF00) return std::nullopt;
    Ranges out;
    out.add(static_cast<uint16_t>(first), static_cast<uint16_t>(first + 0xFF));
    return out;
}

void Values::spread() {
    // Loops that something on a way back has no values for yet. If nothing else happens any more,
    // it never will: a cell that nobody stores to. The other ways count all the same.
    std::vector<Atom> waiting;
    waited.clear();
    while (true) {
        if (queue.empty()) {
            for (const Atom& x : waiting) {
                if (waited.insert(x)) wake(x);
            }
            waiting.clear();
            if (queue.empty()) break;
        }
        const Atom x = queue.front();
        queue.pop_front();
        queued.erase(x);
        steps++;
        const E tree = static_cast<E>(x.v);  // if it is a `Sym` or a `Tree`
        const uint32_t bits = x.tag == Atom::Sym || x.tag == Atom::Tree ? ar.bits(tree) : x.tag == Atom::Cell ? 8 : 16;
        const Set before = sets.contains(x) ? *sets.get(x) : Set::make({});
        if (before->size() == size_t{1} << bits) continue;
        if (work > MAX_WORK || sets.size() > MAX_SETS || (steps % 256 == 0 && a.out_of_time())) work = SIZE_MAX / 2;
        if (work > MAX_WORK) {
            // What is left could still grow, so nothing is known about it.
            given_up += x.tag == Atom::Pointer;
            home.insert(x, UINT16_MAX);
            if (x.tag != Atom::Question) set(x, everything(bits));
            continue;
        }
        met_cut = false;
        std::vector<Def> all;
        switch (x.tag) {
            case Atom::Pointer: all.push_back({pointers[x.v].addr, pointers[x.v].conds}); break;
            case Atom::Tree: all.push_back({tree, {}}); break;
            case Atom::Sym: {
                const auto* d = defs_of(x);
                if (!d) {
                    set(x, everything(bits));
                    continue;
                }
                all = *d;
                break;
            }
            case Atom::Question: continue;
            default: {
                if (const auto* d = defs.get(x)) all = *d;
                const uint16_t addr = static_cast<uint16_t>(x.v);
                if (!reads_back(*a.rom, addr, a.opt.cgb) ||
                    (x.tag != Atom::Cell && !reads_back(*a.rom, static_cast<uint16_t>(addr + 1), a.opt.cgb))) {
                    set(x, everything(bits));
                    continue;
                }
                for (const uint32_t p : landing[addr >> 8]) {
                    const E val = pointers[p].val;
                    const Set& to = *sets.get({Atom::Pointer, p});
                    if (!leads_to(*to, addr) || (ar.bits(val) > 8) != (x.tag != Atom::Cell)) continue;
                    const Key k = a.plain_cell(addr);
                    if (const uint8_t who = pointers[p].exposed; who != 0 && (who & (a.read_by(words, k) | a.stored_by(k))) != 0) mix(x);
                    if (x.tag != Atom::Swapped) {
                        all.push_back({val, {}});
                    } else {
                        const E lo = ar.un(Op::Lo, val);
                        const E hi = ar.un(Op::Hi, val);
                        all.push_back({ar.bin(Op::Concat, lo, hi), {}});
                    }
                }
                break;
            }
        }
        Ranges sum;
        sum.estimated = x.tag == Atom::Sym && is_estimate(tree);
        const auto evaluate = [&](bool back) {
            for (const auto& [e, conds, from_loop] : all) {
                if (from_loop != back) continue;
                // Nothing can be added to everything.
                if (bits <= 8 && sum.size() == size_t{1} << bits) return;
                const bool shared =
                    conds.empty() && x.tag != Atom::Tree && x.tag != Atom::Pointer && !ar.as_const(e);
                sum.merge(*(shared ? get(atom(e).value_or(Atom{Atom::Tree, e}), x) : value_set(x, e, conds)));
            }
        };
        evaluate(false);
        Ranges halves;
        if (x.tag == Atom::Word || x.tag == Atom::Swapped) halves = changed_halves(x);
        sum.merge(halves);
        const uint32_t grown = ++growth[x];
        const bool loops = std::any_of(all.begin(), all.end(), [](const Def& d) { return d.back; });
        std::optional<Ranges> whole;
        if (loops) whole = around_loop(x, tree, all, sum);
        const bool points = bits > 8 || (x.tag == Atom::Sym && low_bytes.contains(tree));
        if (bits <= 8 && points) {
            for (const Def& d : all) low_bytes.insert_all(ar.symbols(d.e));
        }
        if (loops && !whole && !pending && points && !before->estimated) {
            // Following it round by round is right as well, just endless. So this does
            // not have to be tried each time something it depends on has changed.
            const Rounds* known = gone_through.get(tree);
            const bool now = grown > MAX_GROWTH || (known && known->value) ||
                             (std::has_single_bit(grown) && (!known || known->too_long < MAX_TOO_LONG));
            if (now) whole = through_loop(x, tree);
        }
        // Even if there is a result: it lacks the ways that a test of such a value is in.
        const bool waits = loops && pending && !waited.contains(x);
        if (waits) waiting.push_back(x);
        if (whole) {
            sum = std::move(*whole);
        } else if (loops && !waits) {
            evaluate(true);
        }
        if (bits > 8) {
            // Data does not continue from one kind of memory into the next. So a
            // pointer that is moved step by step stays where it started, unless a
            // loop was found to take it further.
            uint16_t areas = whole ? sum.areas() : halves.areas();
            for (const auto& [e, conds, _] : all) {
                const auto from = moved_from(e);
                if (from == x) continue;
                const uint16_t* its = from ? home.get(*from) : nullptr;
                areas = static_cast<uint16_t>(areas | (its ? *its : value_set(x, e, conds)->areas()));
            }
            uint16_t& mine = home.get_or(x, [] { return uint16_t{0}; });
            if ((areas & ~mine) != 0) {
                mine = static_cast<uint16_t>(mine | areas);
                if (const auto* who = users.get(x)) {
                    for (const Atom& u : *who) {
                        if (u.tag != Atom::Question && u != x) wake(u);
                    }
                }
            }
            sum.clip(mine);
        }
        // Sets only grow.
        sum.cut = sum.cut || met_cut;
        sum.merge(*before);
        // A pointer only follows what it is made from, and that has a limit of its own.
        if (grown > MAX_GROWTH && x.tag != Atom::Pointer && !(sum == *before) && sum.size() > 8) {
            if (bits <= 8) {
                sum = Ranges::all(bits);
            } else {
                // It may go on until the end of the memory it is in.
                sum = widened(*before, sum, grown > 2 * MAX_GROWTH);
            }
        }
        const Set result = limited(std::move(sum));
        if (!set(x, result) || x.tag != Atom::Pointer) continue;
        // Tell the cells it can reach now.
        if (!result->few()) continue;
        std::array<bool, 256> told{};
        for (const uint16_t to : result->list()) {
            const uint16_t addr = a.rom->first_address(to), page = addr >> 8;
            if (addr < 0x8000 || std::exchange(told[page], true)) continue;
            if (ar.bits(pointers[x.v].val) > 8) word_landing[page] = true;
            auto& list = landing[page];
            if (!contains(list, static_cast<uint32_t>(x.v))) list.push_back(static_cast<uint32_t>(x.v));
            const auto is_hit = [&](uint16_t at) { return leads_to(*result, at) && !leads_to(*before, at); };
            for (const Atom& cell : asked[page]) {
                const uint16_t at = static_cast<uint16_t>(cell.v);
                if (is_hit(at) || (cell.tag != Atom::Cell && is_hit(static_cast<uint16_t>(at + 1)))) wake(cell);
            }
            // The second half of a word can be the first cell of the page.
            for (const Atom& cell : asked[(page - 1) & 0xFF]) {
                const uint16_t next = static_cast<uint16_t>(cell.v + 1);
                if (cell.tag != Atom::Cell && next >> 8 == page && is_hit(next)) wake(cell);
            }
        }
    }
}

/// Values of `e` given the current sets. `user` is evaluated again when any of
/// them grows.
Set Values::value_set(Atom user, E e, const Conds& conds) {
    if (const auto k = ar.as_const(e)) return one(*k);
    // Usually only a few of the things that a value is made of have changed.
    Fx fx;
    for (const auto& [c, want] : conds) {
        fx.add(c);
        fx.add(want);
    }
    // Others only ask for the result of a large tree; the tree itself computes it.
    if (user == Atom{Atom::Tree, e}) fx.add(1);
    const std::pair key{e, fx.finish()};
    if (const Result* known = computed.get(key)) {
        const bool same = std::all_of(known->from.begin(), known->from.end(), [&](const auto& x) {
            const Set* now = sets.get(x.first);
            return now && now->same(x.second);
        });
        if (same) {
            work += known->from.size();
            for (const auto& [x, _] : known->from) uses(user, x);
            if (inputs) inputs->insert(inputs->end(), known->from.begin(), known->from.end());
            met_cut = met_cut || known->value->cut;
            return known->value;
        }
    }
    std::vector<std::pair<Atom, Set>> from;
    auto* const outer = std::exchange(inputs, &from);
    const bool met = std::exchange(met_cut, false);
    Set value = compute(user, e, conds);
    if (met_cut && !value->cut) {
        Ranges now = *value;
        now.cut = true;
        value = Set::make(std::move(now));
    }
    met_cut = met_cut || met;
    inputs = outer;
    if (from.size() > 8) {
        // The parts of a tree often depend on the same things.
        FxMap<Atom, uint32_t> first;
        size_t n = 0;
        for (size_t i = 0; i < from.size(); i++) {
            const uint32_t at = first.get_or(from[i].first, [&] { return static_cast<uint32_t>(n); });
            if (at != n && from[at].second.same(from[i].second)) continue;
            if (n != i) from[n] = std::move(from[i]);
            n++;
        }
        from.resize(n);
    }
    if (outer) outer->insert(outer->end(), from.begin(), from.end());
    // This only saves time, so it must not take all memory.
    remembered += from.size() + value->runs().size() + 4;
    if (remembered > MAX_REMEMBERED) {
        computed.clear();
        remembered = 0;
    }
    computed.insert(key, {std::move(from), value});
    return value;
}

Set Values::compute(Atom user, E e, const Conds& conds) {
    if (const auto r = rows(user, std::span(&e, 1), conds)) {
        std::vector<uint16_t> v;
        v.reserve(r->size());
        for (const Row& x : *r) v.push_back(x[0]);
        return limited(Ranges::of(std::move(v)));
    }
    if (const auto all = each_value(user, e)) return *all;
    return combine(user, e, {});
}

/// The index of the table of pointers that `hi` and `lo` are read from, if they are the two
/// bytes of an entry and the table starts at a fixed address in ROM. What a table points to
/// comes behind it, so the table is over at the latest where the first of that starts. Often
/// nothing in the program limits the index, and what would be read there leads anywhere.
/// Nothing if the table seems to go on for as long as the index can.
std::optional<Values::Index> Values::table_of(E hi, E lo) const {
    const Node h = ar.node(hi), l = ar.node(lo);
    if (h.op != Op::Load || l.op != Op::Load || h.b != l.b || ar.weight(l.a) > MAX_PIECE || !ar.follows(l.a, h.a)) return std::nullopt;
    const auto unknowns = atoms(std::span(&l.a, 1));
    if (unknowns.size() != 1 || unknowns[0].pair || ar.bits(unknowns[0].e) > 8) return std::nullopt;
    Index out{unknowns[0].e, {}};
    const auto slot = [&](unsigned v) {
        const Pin env[] = {{out.e, static_cast<uint16_t>(v)}};
        return ar.eval_env(l.a, env);
    };
    // Each entry is two bytes, and the index counts them.
    const auto start = slot(0);
    if (!start || *start >= 0x8000) return std::nullopt;
    const auto regs = in_switchable(*start) ? ar.as_const(ar.eval(l.b)) : std::optional(uint16_t{0});
    if (!regs) return std::nullopt;
    const Loc first = loc(in_switchable(*start) ? a.rom->effective_bank(*regs) : uint16_t{0}, *start);
    const unsigned count = 1u << ar.bits(out.e);
    for (unsigned v = 1; v < count; v++) {
        const auto at = slot(v);
        if (!at || (*at != *start + 2 * v && *at != *start + (2 * v & 0xFF))) return std::nullopt;
    }
    const uint32_t area = in_switchable(*start) ? 0x8000 : 0x4000;
    uint32_t end = std::min<uint32_t>(*start + 2 * count, area);
    for (uint32_t at = *start; at + 1 < end; at += 2) {
        const Loc here = first + (at - *start);
        const uint16_t to = static_cast<uint16_t>(a.rom->byte(here) | a.rom->byte(here + 1) << 8);
        // Not in use.
        if (to == 0 || to == 0xFFFF) continue;
        // These are other numbers, or what they point to is elsewhere.
        if (to < at + 2 || to >= area) return std::nullopt;
        end = std::min<uint32_t>(end, to);
    }
    // One entry is no table.
    if (end < *start + 4u) return std::nullopt;
    for (unsigned v = 0; v < count; v++) {
        if (*slot(v) + 1u >= end) out.behind.set(v);
    }
    return out.behind.any() ? std::optional(out) : std::nullopt;
}

/// All of these in a tree.
const std::vector<Values::Index>& Values::tables_of(E e) {
    if (const auto* known = tables_in.get(e)) return *known;
    std::vector<Index> out;
    FxSet<E> seen;
    std::vector<E> todo{e};
    while (!todo.empty()) {
        const E x = todo.back();
        todo.pop_back();
        if (!seen.insert(x)) continue;
        const Node n = ar.node(x);
        if (n.op == Op::Concat) {
            if (const auto index = table_of(n.a, n.b)) out.push_back(*index);
        }
        const int count = arity(n.op);
        if (count >= 1) todo.push_back(n.a);
        if (count >= 2) todo.push_back(n.b);
        if (count >= 3) todo.push_back(n.c);
    }
    tables_in.insert(e, std::move(out));
    return *tables_in.get(e);
}

/// Values of a tree for every combination of what it depends on. Unlike set
/// arithmetic this keeps the halves of a number together. Works for estimates too,
/// but not for reads.
std::optional<Set> Values::each_value(Atom user, E e) {
    const size_t weight = ar.weight(e);
    if (ar.bits(e) <= 8 || atom(e)) return std::nullopt;
    const auto unknowns = atoms(std::span(&e, 1));
    if (unknowns.empty() || unknowns.size() > 3) return std::nullopt;
    std::vector<Set> choices;
    size_t product = 1;
    bool estimated = false;
    for (const Unknown& x : unknowns) {
        choices.push_back(get(x.atom, user));
        product = times(product, choices.back()->size());
        estimated = estimated || choices.back()->estimated;
    }
    if (product > MAX_REACHES) return std::nullopt;
    // A larger tree takes no longer than elsewhere if it depends on little. Its halves often do
    // on the same byte, and each alone would make addresses that do not exist.
    if (weight > MAX_PIECE && times(product, weight) > MAX_PRODUCT * MAX_NODES) return std::nullopt;
    std::vector<std::vector<uint16_t>> values;
    for (const Set& s : choices) values.push_back(s->list());
    std::vector<uint16_t> results;
    results.reserve(product);
    std::vector<Pin> env;
    work += product * weight;
    for (size_t n = 0; n < product; n++) {
        size_t rest = n;
        env.clear();
        for (size_t i = 0; i < unknowns.size(); i++) {
            const uint16_t v = values[i][rest % values[i].size()];
            rest /= values[i].size();
            if (unknowns[i].pair) {
                env.emplace_back(unknowns[i].e, static_cast<uint16_t>(v >> 8));
                env.emplace_back(unknowns[i].low, static_cast<uint16_t>(v & 0xFF));
            } else {
                env.emplace_back(unknowns[i].e, v);
            }
        }
        const auto v = ar.eval_env(e, env);
        if (!v) return std::nullopt;
        results.push_back(*v);
    }
    Ranges out = Ranges::of(std::move(results));
    out.estimated = estimated;
    return limited(std::move(out));
}

/// The 16-bit number that `e` was made from by moving it a little.
std::optional<Values::Atom> Values::moved_from(E e) {
    if (const auto* known = moved.get(e)) return *known;
    const auto find = [&]() -> std::optional<Atom> {
        if (ar.bits(e) <= 8 || ar.weight(e) > MAX_PIECE) return std::nullopt;
        if (const auto x = atom(e)) return x;
        const auto needs = atoms(std::span(&e, 1));
        if (needs.size() != 1) return std::nullopt;
        const Unknown& x = needs[0];
        if (!x.pair && ar.bits(x.e) <= 8) return std::nullopt;
        for (const uint16_t v : {uint16_t{0x1180}, uint16_t{0x5A7F}, uint16_t{0xC3F1}}) {
            std::vector<Pin> env;
            if (x.pair) {
                env = {{x.e, static_cast<uint16_t>(v >> 8)}, {x.low, static_cast<uint16_t>(v & 0xFF)}};
            } else {
                env = {{x.e, v}};
            }
            const auto to = ar.eval_env(e, env);
            if (!to || std::abs(static_cast<int16_t>(*to - v)) > 0x100) return std::nullopt;
        }
        return x.atom;
    };
    const auto from = find();
    moved.insert(e, from);
    return from;
}

/// The same if all that is unknown is a byte from memory, and the conditions are
/// about that byte: then where it was read does not matter. With `any` there need not be
/// conditions.
std::optional<std::vector<Row>> Values::checked(Atom user, std::span<const E> roots, const Conds& conds, bool any) {
    std::vector<E> tested;
    for (const E e : any ? ar.symbols(roots) : std::vector<E>()) {
        if (ar.node(e).op == Op::Load && ar.bits(e) <= 8) tested.push_back(e);
    }
    for (const auto& [test, _] : conds) {
        if (ar.weight(test) > MAX_NODES) continue;
        for (const E s : ar.symbols(test)) {
            if (ar.node(s).op == Op::Load && ar.bits(s) <= 8 && !contains(tested, s)) tested.push_back(s);
        }
    }
    for (const E byte : tested) {
        const bool used = std::any_of(roots.begin(), roots.end(), [&](E e) { return contains(ar.symbols(e), byte); });
        // By itself it is just a value to be limited by the conditions.
        if (!used || contains(roots, byte)) continue;
        const Set all = combine(user, byte, {});
        std::vector<Row> out;
        bool complete = true;
        for (unsigned v = 0; v < 0x100 && complete; v++) {
            if (!all->estimated && !all->contains(static_cast<uint16_t>(v))) continue;
            const Pin env[] = {{byte, static_cast<uint16_t>(v)}};
            const bool ruled_out = std::any_of(conds.begin(), conds.end(), [&](const auto& c) {
                if (ar.weight(c.first) > MAX_NODES) return false;
                work += ar.weight(c.first);
                const auto k = ar.eval_env(c.first, env);
                return k && (*k == 1) != c.second;
            });
            if (ruled_out) continue;
            Row row{};
            for (size_t i = 0; i < roots.size() && complete; i++) {
                work += ar.weight(roots[i]);
                const auto x = ar.eval_env(roots[i], env);
                complete = x.has_value();
                row[i] = x.value_or(0);
            }
            out.push_back(row);
        }
        if (!complete) continue;
        sort_unique(out);
        return out;
    }
    return std::nullopt;
}

/// The ways to each place where ways join that one of `unknowns` is about. If `inc h` follows a
/// carry, then `h` is one more only together with a low byte that had one.
std::vector<std::vector<Values::Way>> Values::ways_to(std::span<const Unknown> unknowns) {
    // Of more ways than this, every value can meet every other one: more is listed then, not less.
    constexpr size_t MAX_ARRIVALS = 16;
    std::vector<std::vector<Way>> out;
    if (unknowns.size() < 2) return out;
    std::map<ScopeId, std::vector<std::pair<size_t, E>>> joined;
    size_t at = 0;
    for (const Unknown& x : unknowns) {
        for (const E e : x.pair ? std::vector<E>{x.e, x.low} : std::vector<E>{x.e}) {
            const Node n = ar.node(e);
            if (n.op == Op::Phi && n.b < NREG && ar.frame_of(n) == 0) joined[n.a].emplace_back(at, e);
            at++;
        }
    }
    for (const auto& [s, symbols] : joined) {
        // Only what is older than the place is still the same there.
        const auto still = [&](E e) {
            if (ar.weight(e) > MAX_PIECE) return false;
            const auto needs = ar.symbols(e);
            return std::all_of(needs.begin(), needs.end(), [&](E x) { return ar.frame_of(ar.node(x)) == 0 && a.is_older(ar.node(x), s); });
        };
        const Scope& scope = a.sc[s];
        const auto edges = a.arrivals(s);
        if (edges.size() > MAX_ARRIVALS) continue;
        std::vector<Way> ways;
        const auto add = [&](const State& st, const Conds& conds) {
            Way way;
            for (const auto& c : conds) {
                if (still(c.first)) way.conds.push_back(c);
            }
            for (const auto& [n, e] : symbols) {
                const E v = a.value(scope.func, st, ar.node(e).b);
                if (still(v)) way.values.emplace_back(n, v);
            }
            ways.push_back(std::move(way));
        };
        for (const Edge* e : edges) add(e->state, e->conds);
        if (a.at_entry(scope)) add(a.f[scope.func].init, {});
        // A way that says nothing allows everything.
        const bool open = std::any_of(ways.begin(), ways.end(), [](const Way& w) { return w.conds.empty() && w.values.empty(); });
        if (!ways.empty() && !open) out.push_back(std::move(ways));
    }
    return out;
}

/// Whether one of the ways to each of these places allows the values in `env`.
bool Values::can_meet(const std::vector<std::vector<Way>>& joins, std::span<const Pin> env) {
    return std::all_of(joins.begin(), joins.end(), [&](const std::vector<Way>& ways) {
        return std::any_of(ways.begin(), ways.end(), [&](const Way& way) {
            const bool holds = std::all_of(way.conds.begin(), way.conds.end(), [&](const auto& c) {
                work += ar.weight(c.first);
                const auto v = ar.eval_env(c.first, env);
                return !v || (*v == 1) == c.second;
            });
            return holds && std::all_of(way.values.begin(), way.values.end(), [&](const auto& x) {
                work += ar.weight(x.second);
                const auto v = ar.eval_env(x.second, env);
                return !v || *v == env[x.first].second;
            });
        });
    });
}

/// Evaluate several trees together for every assignment of their symbols, or
/// nothing if there are too many.
std::optional<std::vector<Row>> Values::rows(Atom user, std::span<const E> roots, const Conds& all_conds) {
    for (const E e : roots) {
        if (ar.weight(e) > MAX_NODES) return std::nullopt;
    }
    if (auto known = checked(user, roots, all_conds)) return known;
    const auto unknowns = atoms(roots);
    std::vector<std::vector<uint16_t>> choices;
    size_t product = 1;
    bool wide = false;
    for (const auto& [x, e, low, pair] : unknowns) {
        const Set s = get(x, user);
        product = times(product, s->size());
        wide = wide || s->size() > MAX_SET || s->estimated;
        if (!wide) choices.push_back(s->list());
    }
    if (wide) return std::nullopt;
    if (product > MAX_PRODUCT) return std::nullopt;
    Conds conds;
    for (const auto& c : all_conds) {
        if (ar.weight(c.first) > MAX_NODES) continue;
        const auto needs = atoms(std::span(&c.first, 1));
        const auto pinned = [&](E e) {
            return std::any_of(unknowns.begin(), unknowns.end(),
                               [&](const Unknown& y) { return y.e == e || (y.pair && y.low == e); });
        };
        const bool known = std::all_of(needs.begin(), needs.end(),
                                       [&](const Unknown& x) { return pinned(x.e) && (!x.pair || pinned(x.low)); });
        if (known) conds.push_back(c);
    }
    // What is behind the end of a table is no entry of it.
    std::vector<std::pair<size_t, std::bitset<0x100>>> behind;
    for (const E e : roots) {
        for (const Index& index : tables_of(e)) {
            // Where its number is in `env`: a pair has two there.
            size_t at = 0;
            for (const Unknown& y : unknowns) {
                if (y.e == index.e && !y.pair) {
                    behind.emplace_back(at, index.behind);
                    break;
                }
                at += y.pair ? 2 : 1;
            }
        }
    }
    const auto joins = ways_to(unknowns);
    std::vector<Row> out;
    std::vector<Pin> env;
    for (size_t n = 0; n < product; n++) {
        size_t rest = n;
        env.clear();
        for (size_t i = 0; i < unknowns.size(); i++) {
            const auto& s = choices[i];
            const uint16_t v = s[rest % s.size()];
            if (unknowns[i].pair) {
                env.emplace_back(unknowns[i].e, static_cast<uint16_t>(v >> 8));
                env.emplace_back(unknowns[i].low, static_cast<uint16_t>(v & 0xFF));
            } else {
                env.emplace_back(unknowns[i].e, v);
            }
            rest /= s.size();
        }
        const bool ruled_out = std::any_of(conds.begin(), conds.end(), [&](const auto& c) {
            work += ar.weight(c.first);
            const auto v = ar.eval_env(c.first, env);
            return v && (*v == 1) != c.second;
        });
        if (ruled_out || !can_meet(joins, env)) continue;
        const bool too_far = std::any_of(behind.begin(), behind.end(), [&](const auto& b) { return b.second.test(env[b.first].second); });
        if (too_far) {
            met_cut = true;
            continue;
        }
        Row row{};
        bool direct = true;
        for (size_t i = 0; i < roots.size(); i++) {
            work += ar.weight(roots[i]);
            if (!direct) continue;
            const auto v = ar.eval_env(roots[i], env);
            direct = v.has_value();
            row[i] = v.value_or(0);
        }
        if (direct) {
            out.push_back(row);
            continue;
        }
        // Reading RAM multiplies the values; only try that for a few.
        if (product > 64) return std::nullopt;
        std::vector<Row> partial{Row{}};
        for (size_t i = 0; i < roots.size(); i++) {
            const Set s = combine(user, roots[i], env);
            if (s->estimated || times(partial.size(), s->size()) > MAX_PRODUCT) return std::nullopt;
            std::vector<Row> longer;
            longer.reserve(partial.size() * s->size());
            for (const Row& p : partial) {
                for (const uint16_t v : s->list()) {
                    longer.push_back(p);
                    longer.back()[i] = v;
                }
            }
            partial = std::move(longer);
        }
        out.insert(out.end(), partial.begin(), partial.end());
        if (out.size() > 4 * MAX_PRODUCT) return std::nullopt;
    }
    sort_unique(out);
    return out;
}

/// Set arithmetic, with some symbols pinned to one value.
Set Values::combine(Atom user, E e, std::span<const Pin> env) {
    if (const auto k = ar.as_const(e)) return one(*k);
    for (const auto& [pinned, v] : env) {
        if (pinned == e) return one(v);
    }
    work++;
    if (const auto x = atom(e)) return get(*x, user);
    // Large trees are evaluated piece by piece, and each piece only once.
    if (ar.weight(e) > MAX_PIECE && env.empty() && user != Atom{Atom::Tree, e}) return get({Atom::Tree, e}, user);
    const Node n = ar.node(e);
    if (n.op == Op::Concat) {
        const Node h = ar.node(n.a), l = ar.node(n.b);
        if (h.op == Op::Load && l.op == Op::Load && ar.follows(l.a, h.a)) {
            const auto* whole = words.whole.get(SYM | l.a);
            const bool halves = !whole || !contains(*whole, std::pair{ar.in_frame(l.c, 0), ar.in_frame(h.c, 0)});
            return fetch_all(user, *combine(user, l.a, env), l.b, env, halves ? Size::Halves : Size::Word);
        }
    }
    if (n.op == Op::Load) return fetch_all(user, *combine(user, n.a, env), n.b, env, Size::Byte);
    const E kids[] = {n.a, n.b, n.c};
    const int count = arity(n.op);
    std::array<Set, 3> choices;
    size_t product = 1;
    bool estimated = false;
    for (int i = 0; i < count; i++) {
        choices[i] = combine(user, kids[i], env);
        estimated = estimated || choices[i]->estimated;
        product = times(product, choices[i]->size());
    }
    Ranges out;
    if (product == 0) return limited(std::move(out));
    if (product > 4096) {
        // Work with whole runs where that is possible.
        std::vector<std::pair<uint32_t, uint32_t>> runs;
        const Common x = choices[0]->common(), y = count > 1 ? choices[1]->common() : Common{};
        Common both;
        const auto each_pair = [&](auto f) {
            const auto &x = choices[0]->runs(), &y = choices[1]->runs();
            if (x.size() * y.size() > 4096) return f(Ranges::Run{choices[0]->min(), choices[0]->max()},
                                                     Ranges::Run{choices[1]->min(), choices[1]->max()});
            for (const auto& p : x) {
                for (const auto& q : y) f(p, q);
            }
        };
        switch (n.op) {
            case Op::Add16:
                each_pair([&](Ranges::Run p, Ranges::Run q) {
                    runs.emplace_back(uint32_t{p.first} + q.first, uint32_t{p.last} + q.last);
                });
                both.mask = std::min(x.low().mask, y.low().mask);
                both.bits = static_cast<uint16_t>((x.bits + y.bits) & both.mask);
                break;
            case Op::Concat:
                each_pair([&](Ranges::Run p, Ranges::Run q) {
                    if (q.first == 0 && q.last == 0xFF) {
                        runs.emplace_back(uint32_t{p.first} << 8, uint32_t{p.last} << 8 | 0xFF);
                        return;
                    }
                    for (uint32_t hi = p.first; hi <= p.last; hi++) runs.emplace_back(hi << 8 | q.first, hi << 8 | q.last);
                });
                both = {static_cast<uint16_t>(x.mask << 8 | (y.mask & 0xFF)),
                        static_cast<uint16_t>(x.bits << 8 | (y.bits & 0xFF))};
                break;
            case Op::Hi:
                for (const auto& p : choices[0]->runs()) runs.emplace_back(p.first >> 8, p.last >> 8);
                both = {static_cast<uint16_t>(x.mask >> 8), static_cast<uint16_t>(x.bits >> 8)};
                break;
            case Op::Lo:
                for (const auto& p : choices[0]->runs()) {
                    if (p.first >> 8 == p.last >> 8) {
                        runs.emplace_back(p.first & 0xFF, p.last & 0xFF);
                    } else {
                        runs.emplace_back(0, 0xFF);
                    }
                }
                both = {static_cast<uint16_t>(x.mask & 0xFF), static_cast<uint16_t>(x.bits & 0xFF)};
                break;
            case Op::And: case Op::Or: case Op::Xor: {
                const auto bits = static_cast<uint16_t>(gblanes::apply(n.op, x.bits, y.bits, 0) & 0xFF);
                uint16_t mask = x.mask & y.mask;
                if (n.op == Op::And) mask |= static_cast<uint16_t>((x.mask & ~x.bits) | (y.mask & ~y.bits));
                if (n.op == Op::Or) mask |= static_cast<uint16_t>(x.bits | y.bits);
                both = {static_cast<uint16_t>(mask & 0xFF), static_cast<uint16_t>(bits & mask)};
                runs.emplace_back(both.bits, both.bits | (~mask & 0xFF));
                break;
            }
            default: return everything(ar.bits(e));
        }
        work += runs.size();
        out.add_all(std::move(runs));
        out.restrict_to(both);
        out.estimated = estimated;
        return limited(std::move(out));
    }
    work += product;
    std::array<std::vector<uint16_t>, 3> values;
    for (int i = 0; i < count; i++) values[i] = choices[i]->list();
    std::vector<uint16_t> results;
    results.reserve(product);
    for (size_t p = 0; p < product; p++) {
        size_t rest = p;
        uint16_t x[3] = {0, 0, 0};
        for (int i = 0; i < count; i++) {
            x[i] = values[i][rest % values[i].size()];
            rest /= values[i].size();
        }
        results.push_back(gblanes::apply(n.op, x[0], x[1], x[2]));
    }
    out = Ranges::of(std::move(results));
    out.estimated = estimated;
    return limited(std::move(out));
}

/// The lower halves of some bytes, one bit for each.
static uint32_t lower_halves(const Ranges& bytes) {
    constexpr uint32_t ALL = 0xFFFF;
    const Common common = bytes.common();
    uint32_t out = 0;
    for (const auto& r : bytes.runs()) {
        for (uint32_t v = r.first; v <= r.last && out != ALL; v++) {
            if (common.has(v)) out |= 1u << (v & 0x0F);
        }
    }
    return out;
}

/// All bytes with one of these lower halves.
static Ranges any_upper_half(uint32_t lower) {
    Ranges out;
    for (uint16_t v = 0; v < 0x100; v++) {
        if ((lower >> (v & 0x0F) & 1) != 0) out.add(v, v);
    }
    return out;
}

/// Everything that can be read at any of these addresses.
Set Values::fetch_all(Atom user, const Ranges& at, E bank, std::span<const Pin> env, Size size) {
    const bool word = size != Size::Byte;
    const uint32_t bits = word ? 16 : 8;
    Ranges out;
    // ROM first: all of it can be looked up.
    const auto part = [&](uint32_t from, uint32_t to) {
        Ranges r;
        for (const auto& x : at.runs()) {
            if (x.last < from || x.first > to) continue;
            r.add(static_cast<uint16_t>(std::max<uint32_t>(x.first, from)), static_cast<uint16_t>(std::min<uint32_t>(x.last, to)));
        }
        r.restrict_to(at.common());
        return r;
    };
    const Rom& rom = *a.rom;
    std::vector<bool> seen;
    const auto read = [&](const Ranges& from, uint16_t b) {
        if (seen.empty()) seen.resize(size_t{1} << bits);
        work += from.size();
        const Common common = from.common();
        for (const auto& r : from.runs()) {
            for (uint32_t x = r.first; x <= r.last; x++) {
                if (!common.has(x)) continue;
                const uint16_t here = static_cast<uint16_t>(x);
                const uint8_t lo = rom.byte(loc(b, here));
                if (!word) {
                    seen[lo] = true;
                } else if (x < 0x7FFF) {
                    seen[static_cast<size_t>(lo | rom.byte(loc(b, static_cast<uint16_t>(x + 1))) << 8)] = true;
                }
            }
        }
    };
    if (const Ranges fixed = part(0, 0x3FFF); !fixed.empty()) read(fixed, 0);
    if (const Ranges banked = part(0x4000, 0x7FFF); !banked.empty()) {
        const Set regs = combine(user, bank, env);
        std::vector<bool> done(rom.banks);
        size_t count = 0;
        for (const uint16_t r : regs->list()) {
            const uint16_t b = rom.effective_bank(r);
            if (done[b]) continue;
            done[b] = true;
            if (times(++count, banked.size()) > MAX_READ) return everything(bits);
            read(banked, b);
        }
    }
    if (!seen.empty()) {
        std::vector<uint16_t> found;
        for (size_t v = 0; v < seen.size(); v++) {
            if (seen[v]) found.push_back(static_cast<uint16_t>(v));
        }
        out = Ranges::of(std::move(found));
    }
    const Ranges ram = part(0x8000, 0xFFFF);
    if (ram.size() > MAX_SET) return everything(bits);
    work += ram.size();
    // All words with one of these high bytes and one of these low ones.
    const auto combined = [&](const Ranges& high, const Ranges& low) {
        std::vector<std::pair<uint32_t, uint32_t>> runs;
        for (const uint32_t h : high.list()) {
            for (const auto& l : low.runs()) runs.emplace_back(h << 8 | l.first, h << 8 | l.last);
        }
        work += runs.size();
        out.add_all(std::move(runs));
        out.estimated = out.estimated || low.estimated || high.estimated;
    };
    // The upper half of a half byte can be anything, so what counts is which lower halves there
    // are. Two of them are no word, whose halves would belong together.
    uint32_t halves = 0, halves_above = 0;
    Ranges above;
    const auto half_read = [&](uint16_t x) {
        const Set held = get({Atom::Cell, a.plain_cell(x)}, user);
        out.estimated = out.estimated || held->estimated;
        return lower_halves(*held);
    };
    for (const uint16_t x : ram.list()) {
        if (rom.keeps_half(x)) {
            halves |= half_read(x);
            const uint16_t next = static_cast<uint16_t>(x + 1);
            if (word && rom.keeps_half(next)) halves_above |= half_read(next);
            else if (word) above.merge(*get({Atom::Cell, a.plain_cell(next)}, user));
            continue;
        }
        const Key k = a.plain_cell(x);
        if (word && are_words(k)) {
            // It is not known which code reads it.
            const Words::Mixed how = a.how_mixed(words, k);
            if (how.stays || how.seen_by != 0 || (how.in_reading && size == Size::Halves)) mix({Atom::Word, k});
            out.merge(*get({Atom::Word, k}, user));
            continue;
        }
        const Set lo = get({Atom::Cell, k}, user);
        if (!word) {
            out.merge(*lo);
            continue;
        }
        const uint16_t next = static_cast<uint16_t>(x + 1);
        const Set hi = rom.keeps_half(next) ? Set::make(any_upper_half(half_read(next))) : get({Atom::Cell, a.plain_cell(next)}, user);
        combined(*hi, *lo);
    }
    if (halves != 0) {
        const Ranges low = any_upper_half(halves);
        above.merge(any_upper_half(halves_above));
        if (word) combined(above, low);
        else out.merge(low);
    }
    out.estimated = out.estimated || at.estimated;
    return limited(std::move(out));
}

// ----- Results --------------------------------------------------------------

std::map<Loc, std::optional<uint16_t>> Values::planted(const Jump& j) {
    constexpr size_t MAX_STACKS = 0x400;
    const Atom asker{Atom::Question, UINT64_MAX};
    // Where this jump takes its address from. What is stored elsewhere is not for it.
    const auto top = a.table_read(j.dest);
    const auto page = top ? page_of(*top) : std::nullopt;
    const Set stacks = page ? Set::make(*page) : top ? value_set(asker, *top, j.conds) : Set::make(Ranges());
    const bool known = !stacks->empty() && !stacks->estimated && stacks->size() <= MAX_STACKS;
    const auto places = known ? stacks->list() : std::vector<uint16_t>();
    const Set banks = value_set(asker, j.bank, {});
    std::map<Loc, std::optional<uint16_t>> out;
    for (size_t n = 0; n < pointers.size(); n++) {
        const Pointer p = pointers[n];
        if (ar.bits(p.val) <= 8) continue;
        const Atom user{Atom::Question, n};
        Set to = get({Atom::Pointer, n}, user);
        // How far a loop has counted can be unknown, but if only the low byte is, it stays in there.
        if (const auto its = to->estimated ? page_of(p.addr) : std::nullopt) to = Set::make(*its);
        if (to->empty() || to->estimated || to->size() > (known ? MAX_STACKS : 64)) continue;
        if (known && std::none_of(places.begin(), places.end(), [&](uint16_t x) { return to->contains(x); })) continue;
        const Set vals = value_set(user, p.val, p.conds);
        std::vector<uint16_t> list;
        if (!vals->estimated && vals->size() <= 64) list = vals->list();
        else if (known) list = copied_words(user, p);
        if (list.size() < 2) continue;
        // The program means the code that it sees at these addresses itself. Which bank a task finds
        // when it starts often cannot be told, because others could have changed that.
        const auto bank = a.known_bank(stored_in[n]);
        // One entry that is no code means that it is a list of something else.
        std::vector<Loc> starts;
        const auto fine = [&](Loc l) { return a.plausible(l) && a.starts_well(l); };
        const bool code = std::all_of(list.begin(), list.end(), [&](uint16_t v) {
            if (v >= 0x8000) return false;
            std::vector<Loc> found;
            if (v < 0x4000) {
                found.push_back(loc(0, v));
            } else if (bank && fine(loc(*bank, v))) {
                found.push_back(loc(*bank, v));
            } else if (banks->size() <= a.rom->banks) {
                for (const uint16_t b : banks->list()) found.push_back(loc(a.rom->effective_bank(b), v));
                sort_unique(found);
            } else {
                for (uint32_t b = 1; b < a.rom->banks; b++) found.push_back(loc(static_cast<uint16_t>(b), v));
            }
            std::erase_if(found, [&](Loc l) { return !fine(l); });
            // Which of several banks it is cannot be told. The others can still be right.
            if (found.size() == 1) starts.push_back(found[0]);
            return !found.empty();
        });
        if (!code) continue;
        for (const Loc start : starts) {
            const auto [at, fresh] = out.emplace(start, bank);
            if (!fresh && at->second != bank) at->second.reset();
        }
    }
    return out;
}

/// The words that a store takes from a table in RAM, as a loop that was executed put them there.
/// Other stores could have changed them, so this is only good for a guess.
std::vector<uint16_t> Values::copied_words(Atom user, const Pointer& p) {
    const Node n = ar.node(p.val);
    if (n.op != Op::Concat || ar.node(n.a).op != Op::Load || ar.node(n.b).op != Op::Load) return {};
    if (!ar.follows(ar.node(n.b).a, ar.node(n.a).a)) return {};
    const Set from = value_set(user, ar.node(n.b).a, p.conds);
    if (from->empty() || from->estimated || from->size() > 64) return {};
    std::vector<uint16_t> out;
    for (const uint16_t at : from->list()) {
        const auto lo = a.likely_byte(at), hi = a.likely_byte(static_cast<uint16_t>(at + 1));
        if (!lo || !hi) return {};
        out.push_back(static_cast<uint16_t>(*hi << 8 | *lo));
    }
    sort_unique(out);
    return out;
}

Ranges Values::reach(ScopeId s, E addr) {
    const Atom user{Atom::Question, uint64_t{s} << 32 | addr};
    Set known = value_set(user, addr, a.sc[s].conds);
    // Asking once registers what is needed; then let it fill in.
    for (int n = 0; n < 12 && !queue.empty(); n++) {
        spread();
        known = value_set(user, addr, a.sc[s].conds);
    }
    return *known;
}

bool Values::may_be_old(ScopeId s, E e) {
    FxSet<E> seen;
    FxSet<Key> cells;
    std::vector<E> todo{e};
    while (!todo.empty()) {
        const E tree = todo.back();
        todo.pop_back();
        for (const E x : ar.symbols(tree)) {
            if (never_old.contains(x) || !seen.insert(x)) continue;
            const Node n = ar.node(x);
            // What the hardware says has nothing to do with memory.
            if (n.op == Op::Hw) continue;
            if (n.op == Op::Init) return true;
            if (n.op == Op::Long) {
                todo.push_back(n.c);
                continue;
            }
            if (n.op == Op::Load && !atom(x)) {
                const Ranges from = reach(s, n.a);
                if (from.empty() || from.cut || from.max() >= 0x8000) return true;
                continue;
            }
            if (is_mem(n.b)) {
                const uint16_t at = static_cast<uint16_t>(n.b);
                if (at >= 0xA000 && at < 0xC000) return true;
                const Key any = a.leads.banks.any(n.b);
                if (cells.insert(any)) {
                    if (const auto* stored = defs.get({Atom::Cell, any})) {
                        for (const Def& d : *stored) todo.push_back(d.e);
                    }
                    const auto same = a.leads.banks.alike(any);
                    for (size_t p = 0; p < pointers.size(); p++) {
                        // Only those that count everywhere else, too.
                        const auto* to = a.pointers.get({stored_in[p], pointers[p].addr});
                        const auto is_hit = [&](Key k) { return to->cells.contains(k); };
                        if (to && to->reach.can_enable() && std::any_of(same.begin(), same.end(), is_hit)) todo.push_back(pointers[p].val);
                    }
                }
                if (n.op == Op::Vol) {
                    todo.push_back(n.a);
                    continue;
                }
                if (n.op == Op::In && a.f[n.a].kind.tag == Kind::Interrupt) {
                    // An interrupt can arrive before anything is stored there. `IE` is 0 then.
                    if (at != 0xFFFF) return true;
                    continue;
                }
            }
            // Where it is not known who calls, or what is called, it can be anything.
            if (n.op == Op::In && a.f[n.a].kind.tag == Kind::Routine && a.f[n.a].callers.empty()) return true;
            if (n.op == Op::Out && a.sites[n.a].callees.empty()) return true;
            const auto from = sources(x);
            if (!from) return true;
            for (const Def& d : *from) todo.push_back(d.e);
        }
    }
    never_old.insert_all(seen);
    return false;
}

Solved Values::solve(JumpId id, E dest, E bank, const Conds& conds, std::optional<E> slot) {
    const Atom user{Atom::Question, UINT64_MAX - id};
    const E zero = ar.k(0);
    const auto table = slot ? slot : a.table_read(dest);
    const E roots[] = {dest, bank, table.value_or(zero)};
    Solved out;
    if (table) out.base = a.table_base(*table);
    // Asking once registers what is needed; then let it fill in.
    for (int n = 0; n < 12; n++) {
        const size_t before = steps;
        rows(user, roots, conds);
        value_set(user, dest, conds);
        spread();
        if (steps == before) break;
    }
    out.half_changed = mixed.contains(user) ? BY_INTERRUPT : 0;
    met_cut = false;
    if (const auto found = rows(user, roots, conds)) {
        std::set<uint16_t> slots;
        for (const Row& r : *found) slots.insert(r[2]);
        const bool unlimited = slots.size() > 64 || met_cut;
        for (const Row& r : *found) out.rows.insert_or_assign(r, unlimited);
        return out;
    }
    // An index from somewhere in memory: with all its values, it is still known which slot of
    // the table each target is from.
    if (const auto found = table ? checked(user, roots, conds, true) : std::nullopt) {
        std::set<uint16_t> slots;
        for (const Row& r : *found) slots.insert(r[2]);
        for (const Row& r : *found) out.rows.insert_or_assign(r, slots.size() > 64 || met_cut);
        if (!out.rows.empty()) return out;
    }
    const Set to = value_set(user, dest, conds);
    const Set in = value_set(user, bank, {});
    if (to->estimated || in->estimated || times(to->size(), in->size()) > 512) {
        out.truncated = true;
        return out;
    }
    for (const uint16_t d : to->list()) {
        for (const uint16_t b : in->list()) out.rows.insert_or_assign(Row{d, b, 0}, to->cut || in->cut);
    }
    return out;
}

}  // namespace gblanes
