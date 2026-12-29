#include "expr.hpp"
#include "flat_set.hpp"
#include "sat.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <stdexcept>
#include <utility>

namespace gblanes {

const char* name_of(Op op) {
    switch (op) {
        case Op::In: return "In";
        case Op::Phi: return "Phi";
        case Op::Out: return "Out";
        case Op::Vol: return "Vol";
        case Op::Hw: return "Hw";
        case Op::Init: return "Init";
        case Op::Load: return "Load";
        case Op::Long: return "Long";
        default: return "";
    }
}

int arity(Op op) {
    switch (op) {
        case Op::Const: case Op::In: case Op::Phi: case Op::Out: case Op::Vol: case Op::Hw: case Op::Init:
        case Op::Long:
            return 0;
        case Op::Hi: case Op::Lo: case Op::Not: case Op::Swap: case Op::Rlc: case Op::Rrc: case Op::Shl:
        case Op::Shr: case Op::Sra: case Op::IsZero: case Op::NotB:
            return 1;
        case Op::CarryAdd: case Op::HalfAdd: case Op::Borrow: case Op::HalfBorrow:
            return 3;
        default:
            return 2;
    }
}

namespace {

uint32_t key_bits(Key k) {
    if ((k >= reg::FZ && k <= reg::FC) || k == reg::IME) return 1;
    return k == reg::SP || k == KEY_RET ? 16 : 8;
}

/// Decimal adjustment: the result and the carry.
std::pair<unsigned, unsigned> daa(unsigned a, unsigned f) {
    const unsigned n = f >> 6 & 1, h = f >> 5 & 1, c = f >> 4 & 1;
    if (n == 1) return {(a - (h * 0x06 + c * 0x60)) & 0xFF, c};
    const unsigned low = h == 1 || (a & 0x0F) > 9 ? 0x06 : 0;
    const bool carry = c == 1 || a > 0x99;
    return {(a + low + (carry ? 0x60 : 0)) & 0xFF, carry};
}

inline uint16_t result(Op op, uint16_t a16, uint16_t b16, uint16_t c16) {
    const unsigned a = a16, b = b16, c = c16;
    unsigned r = 0;
    switch (op) {
        case Op::Concat: r = a << 8 | b; break;
        case Op::Add16: r = a + b; break;
        case Op::Hi: r = a >> 8; break;
        case Op::Lo: r = a & 0xFF; break;
        case Op::Add: r = (a + b) & 0xFF; break;
        case Op::Sub: r = (a - b) & 0xFF; break;
        case Op::And: r = a & b; break;
        case Op::Or: r = a | b; break;
        case Op::Xor: r = a ^ b; break;
        case Op::Not: r = ~a & 0xFF; break;
        case Op::Swap: r = (a << 4 | a >> 4) & 0xFF; break;
        case Op::Rlc: r = (a << 1 | a >> 7) & 0xFF; break;
        case Op::Rrc: r = (a >> 1 | a << 7) & 0xFF; break;
        case Op::Shl: r = a << 1 & 0xFF; break;
        case Op::Shr: r = a >> 1; break;
        case Op::Sra: r = a >> 1 | (a & 0x80); break;
        case Op::Rl: r = (a << 1 | b) & 0xFF; break;
        case Op::Rr: r = a >> 1 | b << 7; break;
        case Op::Daa: r = daa(a, b).first; break;
        case Op::DaaCarry: r = daa(a, b).second; break;
        case Op::PackF: r = a << 6 | b << 4; break;
        case Op::IsZero: r = a == 0; break;
        case Op::NotB: r = a ^ 1; break;
        case Op::Bit: r = a >> b & 1; break;
        case Op::Pair: r = a << 1 | b; break;
        case Op::CarryAdd: r = a + b + c > 0xFF; break;
        case Op::HalfAdd: r = (a & 15) + (b & 15) + c > 15; break;
        case Op::Borrow: r = a < b + c; break;
        case Op::HalfBorrow: r = (a & 15) < (b & 15) + c; break;
        case Op::CarryAdd16: r = a + b > 0xFFFF; break;
        case Op::HalfAdd16: r = (a & 0xFFF) + (b & 0xFFF) > 0xFFF; break;
        case Op::Const: case Op::In: case Op::Phi: case Op::Out: case Op::Vol: case Op::Hw: case Op::Init:
        case Op::Load: case Op::Long:
            assert(!"symbols have no value of their own");
            break;
    }
    return static_cast<uint16_t>(r);
}

// ----- Trying every value ---------------------------------------------------

/// How many bits the unknown behind a symbol has.
uint32_t symbol_bits(const Node& n) {
    switch (n.op) {
        case Op::In: case Op::Phi: case Op::Out: case Op::Vol: case Op::Long: return key_bits(n.b);
        case Op::Init: return key_bits(n.a);
        default: return 8;
    }
}

/// Flags, pairs of flags, bytes and words: trees of different kinds are not
/// exchanged for each other, even if their values are equal.
int kind_of(const Node& n) {
    switch (n.op) {
        case Op::In: case Op::Phi: case Op::Out: case Op::Vol: case Op::Long: case Op::Init:
            return static_cast<int>(symbol_bits(n));
        case Op::Concat: case Op::Add16: return 16;
        case Op::IsZero: case Op::NotB: case Op::Bit: case Op::CarryAdd: case Op::HalfAdd: case Op::Borrow:
        case Op::HalfBorrow: case Op::CarryAdd16: case Op::HalfAdd16: case Op::DaaCarry:
            return 1;
        case Op::Pair: return 2;
        default: return 8;
    }
}

/// Works out trees for all values of the symbols in them, 256 at a time.
class Trials {
public:
    static constexpr size_t LANES = 256;
    using Block = std::array<uint16_t, LANES>;

    explicit Trials(const DiskArray<Node>& all) : nodes(all) {}

    /// Add a tree. If that would be too much to try, nothing changes.
    bool add(E e) {
        const size_t steps_before = steps.size(), symbols_before = symbols.size();
        if (visit(e)) return true;
        steps.resize(steps_before);
        trees.resize(steps_before);
        symbols.resize(symbols_before);
        count_bits();
        return false;
    }
    /// The step that works out a tree, if it is part of what was added.
    std::optional<size_t> find(E e) const {
        const auto at = std::find(trees.begin(), trees.end(), e);
        return at == trees.end() ? std::nullopt : std::optional(static_cast<size_t>(at - trees.begin()));
    }
    size_t size() const { return steps.size(); }
    E tree(size_t step) const { return trees[step]; }
    uint32_t unknown_bits() const { return bits; }

    /// Call `look(n)` for each block; `value(step)[0..n]` are the values then. Stops
    /// when it returns false.
    template <class F>
    void run(F look) {
        values.resize(steps.size());
        const uint32_t total = 1u << bits;
        const size_t lanes = std::min<size_t>(total, LANES);
        for (size_t i = 0; i < steps.size(); i++) {
            if (steps[i].op == Op::Const) values[i].fill(steps[i].a);
        }
        for (uint32_t first = 0; first < total; first += LANES) {
            uint32_t shift = 0;
            for (const Symbol& x : symbols) {
                // An odd factor only changes the order. It makes the first block a
                // good mixture, and most trees need no more than that.
                for (size_t i = 0; i < lanes; i++) {
                    const uint32_t mixed = (first + static_cast<uint32_t>(i)) * 0x9E37u;
                    values[x.step][i] = static_cast<uint16_t>(mixed >> shift & ((1u << x.bits) - 1));
                }
                shift += x.bits;
            }
            for (size_t i = 0; i < steps.size(); i++) {
                const Step& s = steps[i];
                if (s.op == Op::Const || is_symbol(s.op)) continue;
                EVERY[static_cast<size_t>(s.op)](values[s.a], values[s.b], values[s.c], values[i]);
            }
            if (!look(lanes)) return;
        }
    }
    const Block& value(size_t step) const { return values[step]; }

private:
    /// Operands are earlier steps. The value of a constant is in `a`.
    struct Step {
        Op op;
        uint16_t a, b, c;
    };
    struct Symbol {
        size_t step;
        uint32_t bits;
    };
    const DiskArray<Node>& nodes;
    std::vector<Step> steps;
    std::vector<E> trees;
    std::vector<Symbol> symbols;
    std::vector<Block> values;
    uint32_t bits = 0;

    void count_bits() {
        bits = 0;
        for (const Symbol& x : symbols) bits += x.bits;
    }
    /// `above` trees wait for this one. They all take a step, so there is no need to go down a
    /// deep tree to see that it has too many.
    bool visit(E e, size_t above = 0) {
        if (find(e)) return true;
        if (steps.size() + above >= MAX_TRIED_NODES) return false;
        const Node n = nodes[e];
        Step s{n.op, 0, 0, 0};
        if (n.op == Op::Const) {
            s.a = static_cast<uint16_t>(n.a);
        } else if (is_symbol(n.op)) {
            symbols.push_back({steps.size(), symbol_bits(n)});
            count_bits();
            if (bits > MAX_TRIED_BITS) return false;
        } else {
            const int count = arity(n.op);
            const E kids[] = {n.a, n.b, n.c};
            uint16_t* const places[] = {&s.a, &s.b, &s.c};
            for (int i = 0; i < count; i++) {
                if (!visit(kids[i], above + 1)) return false;
                *places[i] = static_cast<uint16_t>(*find(kids[i]));
            }
        }
        if (steps.size() >= MAX_TRIED_NODES) return false;
        steps.push_back(s);
        trees.push_back(e);
        return true;
    }

    using Every = void (*)(const Block&, const Block&, const Block&, Block&);
    template <Op OP>
    static void every(const Block& a, const Block& b, const Block& c, Block& out) {
        for (size_t i = 0; i < LANES; i++) out[i] = result(OP, a[i], b[i], c[i]);
    }
    template <size_t... N>
    static constexpr std::array<Every, sizeof...(N)> table(std::index_sequence<N...>) {
        return {&every<static_cast<Op>(N)>...};
    }
    static const std::array<Every, static_cast<size_t>(Op::DaaCarry) + 1> EVERY;
};
const std::array<Trials::Every, static_cast<size_t>(Op::DaaCarry) + 1> Trials::EVERY =
    Trials::table(std::make_index_sequence<static_cast<size_t>(Op::DaaCarry) + 1>{});

}  // namespace

uint16_t apply(Op op, uint16_t a, uint16_t b, uint16_t c) { return result(op, a, b, c); }

E Arena::intern(const Node& n) {
    if (nodes.size() * 2 >= table.size()) grow_table();
    const size_t mask = table.size() - 1;
    size_t at = hash(n) & mask;
    for (; table[at]; at = (at + 1) & mask) {
        if (nodes[table[at] - 1] == n) return table[at] - 1;
    }
    const bool atom = arity(n.op) == 0;
    Info m{0, 1, n.op == Op::Const || n.op == Op::In};
    if (const int count = arity(n.op); count > 0) {
        unsigned weight = 1;
        m.pure = n.op != Op::Load;
        const E kids[] = {n.a, n.b, n.c};
        for (int i = 0; i < count; i++) {
            weight += info[kids[i]].weight;
            m.pure = m.pure && info[kids[i]].pure;
        }
        m.weight = static_cast<uint16_t>(std::min(weight, 0xFFFFu));
    }
    if (nodes.size() >= SYM) throw std::length_error("expression arena is full");
    const E e = static_cast<E>(nodes.size());
    if (atom && n.op != Op::Vol && n.op != Op::Long) m.value = e + 1;
    nodes.push_back(n);
    info.push_back(m);
    table[at] = e + 1;
    return e;
}

void Arena::grow_table() {
    // Give the old one back first: it can be made again from the nodes.
    const size_t size = std::max<size_t>(table.size() * 2, 1024);
    table = {};
    table.resize(size);
    for (size_t e = 0; e < nodes.size(); e++) {
        size_t at = hash(nodes[e]) & (size - 1);
        while (table[at]) at = (at + 1) & (size - 1);
        table[at] = static_cast<uint32_t>(e + 1);
    }
}

/// Take a node out of the hash table.
void Arena::unlink(E e) {
    const size_t mask = table.size() - 1;
    size_t hole = hash(nodes[e]) & mask;
    while (table[hole] != e + 1) hole = (hole + 1) & mask;
    // Close the gap: move up every later entry that may be stored that early.
    for (size_t at = (hole + 1) & mask; table[at]; at = (at + 1) & mask) {
        const size_t home = hash(nodes[table[at] - 1]) & mask;
        if (((at - home) & mask) >= ((at - hole) & mask)) {
            table[hole] = table[at];
            hole = at;
        }
    }
    table[hole] = 0;
}

uint32_t Arena::moment(const Moment& m) {
    return moment_ids.get_or(m, [&] {
        moments.push_back(m);
        return REPEATED | static_cast<uint32_t>(moments.size() - 1);
    });
}

uint32_t Arena::in_frame(uint32_t when, uint32_t frame) {
    Moment m{at_of(when), number_of(when), frame};
    return m.n == 0 && frame == 0 ? m.at : moment(m);
}

std::string Arena::show_when(uint32_t when) const {
    std::string s = show_loc(at_of(when));
    const uint32_t n = number_of(when) & ~BY_POINTER;
    if ((n & IN_COPY) != 0) s += "'" + std::to_string(n & ~IN_COPY);
    else if (n != 0) s += "#" + std::to_string(n + 1);
    return s;
}

void Arena::begin_trial() {
    if (trial) throw std::logic_error("a trial within a trial");
    running.clear();
    trial = static_cast<E>(nodes.size());
    valued.clear();
}

FxMap<E, E> Arena::end_trial(const std::vector<E>& roots) {
    const E first = *trial;
    trial.reset();
    // What the roots consist of. The key of a symbol can contain a tree, too.
    std::vector<E> needed, todo;
    FxSet<E> seen;
    const auto need = [&](E e) {
        if (e >= first && seen.insert(e)) todo.push_back(e);
    };
    const auto has_key = [](Op op) { return op == Op::In || op == Op::Phi || op == Op::Out || op == Op::Vol; };
    for (const E e : roots) need(e);
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        needed.push_back(e);
        const Node n = node(e);
        const int count = n.op == Op::Vol ? 1 : arity(n.op);
        if (count >= 1) need(n.a);
        if (count >= 2) need(n.b);
        if (count >= 3 || n.op == Op::Long) need(n.c);
        if (has_key(n.op) && is_sym(n.b)) need(n.b & ~SYM);
    }
    // A tree is always younger than its parts.
    std::sort(needed.begin(), needed.end());
    std::vector<Node> kept;
    for (const E e : needed) kept.push_back(node(e));
    for (E e = static_cast<E>(nodes.size()); e-- > first;) unlink(e);
    nodes.truncate(first);
    info.truncate(first);
    for (const E e : valued) info[e].value = 0;
    valued.clear();
    FxMap<E, E> moved;
    const auto now = [&](E e) { return e < first ? e : *moved.get(e); };
    for (size_t i = 0; i < needed.size(); i++) {
        Node n = kept[i];
        const int count = n.op == Op::Vol ? 1 : arity(n.op);
        if (count >= 1) n.a = now(n.a);
        if (count >= 2) n.b = now(n.b);
        if (count >= 3 || n.op == Op::Long) n.c = now(n.c);
        if (has_key(n.op) && is_sym(n.b)) n.b = SYM | now(n.b & ~SYM);
        moved.insert(needed[i], intern(n));
    }
    return moved;
}

void Arena::set_value(E e, E value) {
    info[e].value = value + 1;
    if (trial && e < *trial && value >= *trial) valued.push_back(e);
}

E Arena::eval(E e) {
    if (const uint32_t known = info[e].value) return known - 1;
    const Node n = node(e);
    E r;
    if (n.op == Op::Vol) {
        r = sym(Op::Vol, eval(n.a), n.b, n.c);
    } else if (n.op == Op::Long) {
        const E full = eval(n.c);
        r = as_const(full) ? full : sym(Op::Long, n.a, n.b, full);
    } else {
        const int count = arity(n.op);
        const E a = eval(n.a);
        const E b = count >= 2 ? eval(n.b) : 0;
        const E c = count >= 3 ? eval(n.c) : n.c;
        r = mk(n.op, a, b, c);
    }
    set_value(e, r);
    // Evaluating twice changes nothing.
    if (r != e) set_value(r, r);
    return r;
}

bool Arena::is_from_run(E e) const {
    if (!has_readings()) return false;
    const auto from = symbols(e);
    return std::any_of(from.begin(), from.end(), [&](E s) {
        const Node n = node(s);
        return (n.op == Op::Hw && is_running(n.b)) || ((n.op == Op::Load || n.op == Op::Vol) && is_running(n.c));
    });
}

bool Arena::is_evaluated(E e) const {
    if (info[e].value) return info[e].value == e + 1;
    const Node n = node(e);
    switch (n.op) {
        case Op::Vol: return is_evaluated(n.a);
        case Op::Long: return is_evaluated(n.c);
        case Op::Load: return is_evaluated(n.a) && is_evaluated(n.b);
        default: return false;
    }
}

/// Whether a tree can be one step of calculating with a word a byte at a time: a
/// half, the carry between them, or a high byte with the carry added. `join_bytes`
/// has to recognize these, so they stay as they are even if they are known. What is
/// made from them is still settled, and so are conditions.
bool Arena::belongs_to_word(const Node& n) const {
    switch (n.op) {
        case Op::Hi: case Op::Lo: case Op::CarryAdd: return true;
        case Op::Bit: return is(n.b, 7);
        case Op::Rl: return node(n.b).op == Op::Bit;
        case Op::Add: {
            const auto carries = [&](E e) {
                const Node x = node(e);
                return x.op == Op::CarryAdd || (x.op == Op::Add && belongs_to_word(x));
            };
            return carries(n.a) || carries(n.b);
        }
        default: return false;
    }
}

E Arena::settle(E e) {
    if (const uint32_t known = info[e].value) return known - 1;
    const Node n = node(e);
    if (is_symbol(n.op) || n.op == Op::Const) return e;
    const E kids[] = {n.a, n.b, n.c};
    for (int i = 0; i < arity(n.op); i++) {
        // Somebody will evaluate all of it later.
        if (!is_evaluated(kids[i])) return e;
    }
    E is = e;
    if (Trials trials(nodes); !belongs_to_word(n) && trials.add(e)) {
        const size_t root = trials.size() - 1;
        const int kind = kind_of(n);
        // The parts that have had the same value so far. What is inside of a word that
        // was taken apart does not count: it would be separated from the other half.
        std::vector<size_t> same, todo{root};
        std::vector<char> seen(root + 1);
        while (!todo.empty()) {
            const size_t i = todo.back();
            todo.pop_back();
            if (std::exchange(seen[i], char{1})) continue;
            const Node part = node(trials.tree(i));
            if (i != root && part.op != Op::Const && kind_of(part) == kind) same.push_back(i);
            if (is_symbol(part.op) || part.op == Op::Hi || part.op == Op::Lo) continue;
            const E inside[] = {part.a, part.b, part.c};
            for (int x = 0; x < arity(part.op); x++) todo.push_back(*trials.find(inside[x]));
        }
        std::sort(same.begin(), same.end());
        std::optional<uint16_t> number;
        bool constant = true;
        trials.run([&](size_t lanes) {
            const uint16_t* const v = trials.value(root).data();
            if (!number) number = v[0];
            constant = constant && std::all_of(v, v + lanes, [&](uint16_t x) { return x == *number; });
            std::erase_if(same, [&](size_t i) { return !std::equal(v, v + lanes, trials.value(i).data()); });
            return constant || !same.empty();
        });
        if (constant) {
            is = k(*number);
        } else if (!same.empty()) {
            // Parts come before what they are part of, so this is the innermost.
            is = eval(trials.tree(same.front()));
        }
    }
    set_value(e, is);
    return is;
}

E Arena::truth(E e) {
    e = eval(e);
    // Anything else has been tried already.
    if (!belongs_to_word(node(e))) return e;
    for (const bool v : {false, true}) {
        const std::pair<E, bool> cond{e, v};
        if (!possible(std::span(&cond, 1))) return k(v ? 0 : 1);
    }
    return e;
}

namespace {

/// Trees as circuits. What is hard to build, or unknown, can be anything.
class Circuit {
public:
    Sat sat;

    Circuit(const Arena& arena) : ar(arena) {}

    /// Nothing if this is getting too large.
    std::optional<Sat::Word> build(E root) {
        std::vector<std::pair<E, bool>> todo{{root, false}};
        while (!todo.empty()) {
            const auto [e, ready] = todo.back();
            if (known.contains(e)) {
                todo.pop_back();
                continue;
            }
            if (known.size() > MAX_TREES) return std::nullopt;
            const Node n = ar.node(e);
            const int count = n.op == Op::Load ? 0 : arity(n.op);
            if (!ready) {
                todo.back().second = true;
                if (count >= 1) todo.emplace_back(n.a, false);
                if (count >= 2) todo.emplace_back(n.b, false);
                if (count >= 3) todo.emplace_back(n.c, false);
                continue;
            }
            todo.pop_back();
            known.insert(e, make(e, n));
        }
        return *known.get(root);
    }

private:
    static constexpr size_t MAX_TREES = 400;
    using Lit = Sat::Lit;
    using Word = Sat::Word;
    const Arena& ar;
    FxMap<E, Word> known;

    static Word zero() {
        Word w;
        w.fill(Sat::FALSE);
        return w;
    }
    static Word single(Lit x) {
        Word w = zero();
        w[0] = x;
        return w;
    }
    static Word inverse(Word w, int n) {
        for (int i = 0; i < n; i++) w[i] = Sat::no(w[i]);
        return w;
    }
    Word make(E e, const Node& n) {
        Word out = zero();
        if (n.op == Op::Const) {
            for (int i = 0; i < 16; i++) out[i] = (n.a >> i & 1) != 0 ? Sat::TRUE : Sat::FALSE;
            return out;
        }
        if (n.op == Op::Load || arity(n.op) == 0 || n.op == Op::Daa || n.op == Op::DaaCarry) {
            for (uint32_t i = 0; i < std::min(ar.bits(e), 16u); i++) out[i] = sat.fresh();
            return out;
        }
        const Word a = *known.get(n.a), b = arity(n.op) >= 2 ? *known.get(n.b) : zero();
        const Lit c = arity(n.op) >= 3 ? (*known.get(n.c))[0] : Sat::FALSE;
        /// The low half of a byte.
        const auto nibble = [](Word w) {
            for (int i = 4; i < 16; i++) w[i] = Sat::FALSE;
            return w;
        };
        const auto borrow = [&](const Word& x, const Word& y, int bits) {
            return Sat::no(sat.sum(x, inverse(y, bits), Sat::no(c), bits).second);
        };
        switch (n.op) {
            case Op::Concat:
                for (int i = 0; i < 8; i++) out[i] = b[i], out[i + 8] = a[i];
                return out;
            case Op::Add16: return sat.sum(a, b, Sat::FALSE, 16).first;
            case Op::Hi:
                for (int i = 0; i < 8; i++) out[i] = a[i + 8];
                return out;
            case Op::Lo:
                for (int i = 0; i < 8; i++) out[i] = a[i];
                return out;
            case Op::Add: return sat.sum(a, b, Sat::FALSE, 8).first;
            case Op::Sub: return sat.sum(a, inverse(b, 8), Sat::TRUE, 8).first;
            case Op::And:
                for (int i = 0; i < 8; i++) out[i] = sat.both(a[i], b[i]);
                return out;
            case Op::Or:
                for (int i = 0; i < 8; i++) out[i] = sat.either(a[i], b[i]);
                return out;
            case Op::Xor:
                for (int i = 0; i < 8; i++) out[i] = sat.differ(a[i], b[i]);
                return out;
            case Op::Not: return inverse(a, 8);
            case Op::Swap:
                for (int i = 0; i < 8; i++) out[i] = a[(i + 4) % 8];
                return out;
            case Op::Rlc:
                for (int i = 0; i < 8; i++) out[i] = a[(i + 7) % 8];
                return out;
            case Op::Rrc:
                for (int i = 0; i < 8; i++) out[i] = a[(i + 1) % 8];
                return out;
            case Op::Shl: case Op::Rl:
                for (int i = 1; i < 8; i++) out[i] = a[i - 1];
                if (n.op == Op::Rl) out[0] = b[0];
                return out;
            case Op::Shr: case Op::Rr: case Op::Sra:
                for (int i = 0; i < 7; i++) out[i] = a[i + 1];
                if (n.op != Op::Shr) out[7] = n.op == Op::Rr ? b[0] : a[7];
                return out;
            case Op::PackF:
                out[7] = a[1], out[6] = a[0], out[5] = b[1], out[4] = b[0];
                return out;
            case Op::IsZero: return single(Sat::no(sat.any(a, 16)));
            case Op::NotB: return single(Sat::no(a[0]));
            case Op::Bit: {
                const auto which = ar.as_const(n.b);
                return single(which && *which < 16 ? a[*which] : sat.fresh());
            }
            case Op::Pair:
                out[1] = a[0], out[0] = b[0];
                return out;
            case Op::CarryAdd: return single(sat.sum(a, b, c, 8).second);
            case Op::HalfAdd: return single(sat.sum(nibble(a), nibble(b), c, 4).second);
            case Op::Borrow: return single(borrow(a, b, 8));
            case Op::HalfBorrow: return single(borrow(nibble(a), nibble(b), 4));
            case Op::CarryAdd16: return single(sat.sum(a, b, Sat::FALSE, 16).second);
            case Op::HalfAdd16: return single(sat.sum(a, b, Sat::FALSE, 12).second);
            default: break;
        }
        for (uint32_t i = 0; i < std::min(ar.bits(e), 16u); i++) out[i] = sat.fresh();
        return out;
    }
};

}  // namespace

bool Arena::solvable(std::span<const std::pair<E, bool>> conds) const {
    /// How often it may run into a contradiction before it gives up.
    constexpr uint32_t BUDGET = 400;
    std::vector<std::pair<E, bool>> key(conds.begin(), conds.end());
    sort_unique(key);
    if (const auto known = solved.find(key); known != solved.end()) return known->second;
    Circuit circuit(*this);
    bool found = true;
    for (const auto& [e, want] : key) {
        const auto w = circuit.build(e);
        // Fewer conditions only make more possible.
        if (w) circuit.sat.require(want ? (*w)[0] : Sat::no((*w)[0]));
    }
    found = circuit.sat.solve(BUDGET).value_or(true);
    // Trees made on trial are forgotten, and their numbers used again.
    if (!on_trial()) solved.emplace(std::move(key), found);
    return found;
}

bool Arena::possible(std::span<const std::pair<E, bool>> conds) const {
    if (conds.empty()) return true;
    Trials trials(nodes);
    if (!trials.add(conds[0].first)) return solvable(conds);
    std::vector<char> added(conds.size());
    added[0] = 1;
    // Always take the one that adds the fewest unknown bits, among those that share
    // a symbol with what is there.
    while (true) {
        std::optional<size_t> best;
        uint32_t fewest = 0;
        for (size_t i = 1; i < conds.size(); i++) {
            if (added[i]) continue;
            uint32_t more = 0;
            bool shares = false;
            for (const E s : symbols(conds[i].first)) {
                // What the address of a read depends on does not count.
                if (trials.find(s)) shares = true;
                else more += symbol_bits(node(s));
            }
            if (shares && (!best || more < fewest)) best = i, fewest = more;
        }
        if (!best) break;
        added[*best] = trials.add(conds[*best].first) ? 1 : 2;
    }
    std::vector<std::pair<size_t, uint16_t>> wanted;
    for (size_t i = 0; i < conds.size(); i++) {
        if (added[i] == 1) wanted.emplace_back(*trials.find(conds[i].first), conds[i].second);
    }
    bool found = false;
    trials.run([&](size_t lanes) {
        for (size_t lane = 0; lane < lanes && !found; lane++) {
            found = std::all_of(wanted.begin(), wanted.end(),
                                [&](const auto& w) { return trials.value(w.first)[lane] == w.second; });
        }
        return !found;
    });
    // Some of them were too much to try.
    if (found && std::find(added.begin(), added.end(), 2) != added.end()) return solvable(conds);
    return found;
}

E Arena::make(Op op, E a, E b, E c) {
    const Node na = node(a);
    const int count = arity(op);
    switch (op) {
        case Op::Xor: case Op::Sub:
            if (a == b) return k(0);
            break;
        case Op::And: case Op::Or:
            if (a == b) return a;
            break;
        // The halves of a pair, and pairs of halves. Splitting an address that is
        // written out in the program evaluates nothing.
        case Op::Hi:
            if (na.op == Op::Concat) return na.a;
            if (na.op == Op::Const) return k(static_cast<uint16_t>(na.a >> 8));
            break;
        case Op::Lo:
            if (na.op == Op::Concat) return na.b;
            if (na.op == Op::Const) return k(static_cast<uint16_t>(na.a & 0xFF));
            break;
        case Op::Concat: {
            const Node nb = node(b);
            if (na.op == Op::Hi && nb.op == Op::Lo && na.a == nb.a) return na.a;
            if (na.op == Op::Const && nb.op == Op::Const) return k(static_cast<uint16_t>(na.a << 8 | nb.a));
            break;
        }
        // A flag that was saved with the others.
        case Op::Bit:
            if (na.op == Op::PackF && node(b).op == Op::Const) {
                const uint32_t v = node(b).a;
                if (v < 4) return k(0);
                const Node pair = node(v >= 6 ? na.a : na.b);
                if (pair.op == Op::Pair) return v & 1 ? pair.a : pair.b;
            }
            break;
        default: break;
    }
    return intern({op, a, count >= 2 ? b : 0, count >= 3 ? c : 0});
}

std::optional<E> Arena::find_symbol(Op op, uint32_t a, uint32_t b) const {
    if (table.empty()) return std::nullopt;
    const Node n{op, a, b, 0};
    const size_t mask = table.size() - 1;
    for (size_t at = hash(n) & mask; table[at]; at = (at + 1) & mask) {
        if (nodes[table[at] - 1] == n) return table[at] - 1;
    }
    return std::nullopt;
}

std::optional<uint16_t> Arena::rom_word(uint16_t a, std::optional<uint16_t> regs) const {
    if (a < 0x4000) return rom->byte(a);
    if (a >= 0x8000 || !regs) return std::nullopt;
    return rom->byte(loc(rom->effective_bank(*regs), a));
}

E Arena::load(E addr, E bank, Loc at) {
    if (const auto a = as_const(addr)) {
        if (const auto v = rom_word(*a, as_const(bank))) return k(*v);
    }
    return intern({Op::Load, addr, bank, at});
}

E Arena::mk(Op op, E a, E b, E c) {
    if (op == Op::Load) return load(a, b, c);
    return settle(simplify(op, a, b, c));
}

/// What the rules make of an operator and its operands.
E Arena::simplify(Op op, E a, E b, E c) {
    const int count = arity(op);
    {
        const auto x = as_const(a);
        const auto y = count >= 2 ? as_const(b) : std::optional(uint16_t{0});
        const auto z = count >= 3 ? as_const(c) : std::optional(uint16_t{0});
        if (x && y && z) return k(apply(op, *x, *y, *z));
    }
    const bool commutes = op == Op::Add || op == Op::Add16 || op == Op::And || op == Op::Or || op == Op::Xor;
    if (commutes && as_const(a)) std::swap(a, b);
    const Node na = node(a);
    const std::optional<uint16_t> kb = count >= 2 ? as_const(b) : std::nullopt;
    if (kb) {
        const uint16_t v = *kb;
        const bool nested = na.op == op;
        switch (op) {
            case Op::Add: case Op::Add16: case Op::And: case Op::Or: case Op::Xor:
                if (op == Op::And) {
                    if (v == 0) return b;
                    if (v == 0xFF) return a;
                } else {
                    if (v == 0) return a;
                    if (op == Op::Or && v == 0xFF) return b;
                }
                if (nested) {
                    if (const auto w = as_const(na.b)) return mk(op, na.a, k(apply(op, v, *w, 0)), 0);
                }
                // Bits that are set first and then removed again, and the other way around.
                if (op == Op::And && na.op == Op::Or) {
                    if (const auto w = as_const(na.b)) {
                        if ((*w & v) == 0) return mk(op, na.a, b, 0);
                        if ((*w & v) == v) return b;
                    }
                    // One of two halves that were put together. `settle` finds that as well, but only
                    // after trying all values.
                    const Node x = node(na.a), y = node(na.b);
                    if (x.op == Op::And && y.op == Op::And && is_symbol(node(x.a).op) && is_symbol(node(y.a).op)) {
                        const auto p = as_const(x.b), q = as_const(y.b);
                        if (p && q && (*p & v) == *p && (*q & v) == 0) return na.a;
                        if (p && q && (*p & v) == 0 && (*q & v) == *q) return na.b;
                    }
                }
                if (op == Op::Or && na.op == Op::And) {
                    if (const auto w = as_const(na.b); w && (*w | v) == 0xFF) return mk(op, na.a, b, 0);
                }
                break;
            case Op::Sub:
                return mk(Op::Add, a, k(static_cast<uint16_t>(-v & 0xFF)), 0);
            case Op::Bit:
                if (na.op == Op::PackF) {
                    if (v < 4) return k(0);
                    const Node pair = node(v >= 6 ? na.a : na.b);
                    if (pair.op == Op::Pair) return v & 1 ? pair.a : pair.b;
                }
                break;
            case Op::CarryAdd: case Op::HalfAdd: case Op::Borrow: case Op::HalfBorrow:
                if (v == 0 && is(c, 0)) return k(0);
                break;
            default: break;
        }
    }
    switch (op) {
        case Op::Sub:
            if (a == b) return k(0);
            if (const auto d = cancel(a, b)) return *d;
            break;
        case Op::Xor:
            if (a == b) return k(0);
            break;
        case Op::And: case Op::Or:
            if (a == b) return a;
            break;
        case Op::Borrow: case Op::HalfBorrow:
            if (a == b && is(c, 0)) return k(0);
            break;
        case Op::Concat: {
            const Node nb = node(b);
            if (na.op == Op::Hi && nb.op == Op::Lo && na.a == nb.a) return na.a;
            if (const auto e = join_bytes(a, b)) return *e;
            break;
        }
        // Keep the constant part of an address outermost.
        case Op::Add16:
            if (!kb) {
                const Node nb = node(b);
                if (na.op == Op::Add16 && as_const(na.b)) return mk(Op::Add16, mk(Op::Add16, na.a, b, 0), na.b, 0);
                if (nb.op == Op::Add16 && as_const(nb.b)) return mk(Op::Add16, mk(Op::Add16, a, nb.a, 0), nb.b, 0);
            }
            break;
        case Op::Hi:
            if (na.op == Op::Concat) return na.a;
            break;
        case Op::Lo:
            if (na.op == Op::Concat) return na.b;
            break;
        case Op::NotB: case Op::Not: case Op::Swap:
            if (na.op == op) return na.a;
            break;
        default: break;
    }
    return intern({op, a, count >= 2 ? b : 0, count >= 3 ? c : 0});
}

/// The terms of a sum of bytes, and its constant part. Nothing if there are too
/// many: `x * 5` is five of them.
std::optional<std::pair<std::vector<E>, uint16_t>> Arena::terms(E root) const {
    constexpr size_t MAX_TERMS = 32;
    std::vector<E> out, todo{root};
    unsigned k = 0;
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        const Node n = node(e);
        if (n.op == Op::Const) {
            k += n.a;
        } else if (n.op == Op::Add) {
            todo.push_back(n.b);
            todo.push_back(n.a);
        } else {
            out.push_back(e);
        }
        if (out.size() + todo.size() > MAX_TERMS) return std::nullopt;
    }
    return std::pair(std::move(out), static_cast<uint16_t>(k & 0xFF));
}

E Arena::sum(const std::vector<E>& terms, uint16_t constant) {
    E e = k(0);
    for (const E t : terms) e = bin(Op::Add, e, t);
    return bin(Op::Add, e, k(constant & 0xFF));
}

/// `a - b` where every term of `b` is also a term of `a`.
std::optional<E> Arena::cancel(E a, E b) {
    auto x = terms(a);
    if (!x) return std::nullopt;
    const auto y = terms(b);
    if (!y) return std::nullopt;
    for (const E t : y->first) {
        const auto at = std::find(x->first.begin(), x->first.end(), t);
        if (at == x->first.end()) return std::nullopt;
        x->first.erase(at);
    }
    return sum(x->first, static_cast<uint16_t>(x->second - y->second));
}

/// Recognize 16-bit arithmetic done a byte at a time: `add` then `adc`, and a
/// doubling that shifts the top bit into the high byte.
std::optional<E> Arena::join_bytes(E hi, E lo) {
    const Node h = node(hi), l = node(lo);
    if (h.op == Op::Rl && l.op == Op::Shl) {
        const Node c = node(h.b);
        if (c.op == Op::Bit && c.a == l.a && is(c.b, 7)) {
            const E x = bin(Op::Concat, h.a, l.a);
            return bin(Op::Add16, x, x);
        }
    }
    if (h.op == Op::Add) {
        // A whole number of pages further on.
        if (const auto v = as_const(h.b)) {
            const E x = bin(Op::Concat, h.a, lo);
            return bin(Op::Add16, x, k(static_cast<uint16_t>(*v << 8)));
        }
    }
    if (l.op != Op::Add) return std::nullopt;
    const auto low = as_const(l.b);
    if (!low) return std::nullopt;
    auto parts = terms(hi);
    if (!parts) return std::nullopt;
    auto& [high, top] = *parts;
    const auto carry = std::find_if(high.begin(), high.end(), [&](E t) {
        const Node n = node(t);
        return n.op == Op::CarryAdd && is(n.c, 0) && ((n.a == l.a && n.b == l.b) || (n.b == l.a && n.a == l.b));
    });
    if (carry == high.end()) return std::nullopt;
    high.erase(carry);
    const E x = bin(Op::Concat, sum(high, 0), l.a);
    return bin(Op::Add16, x, k(static_cast<uint16_t>(top << 8 | *low)));
}

uint32_t Arena::scale(E e) const {
    const Node n = node(e);
    switch (n.op) {
        case Op::Const: return 0;
        case Op::Add: case Op::Add16: return scale(n.a) + scale(n.b);
        case Op::Shl: case Op::Rlc: return 2 * scale(n.a);
        case Op::Concat: return scale(n.b);
        case Op::Lo: case Op::And: return scale(n.a);
        default: return 1;
    }
}

std::pair<std::optional<E>, uint16_t> Arena::base_offset(E e) const {
    const Node n = node(e);
    if (n.op == Op::Const) return {std::nullopt, static_cast<uint16_t>(n.a)};
    if (n.op == Op::Add16) {
        if (const auto v = as_const(n.b)) return {n.a, *v};
    }
    return {e, uint16_t{0}};
}

bool Arena::follows(E a, E b) const {
    const auto [x, i] = base_offset(a);
    const auto [y, j] = base_offset(b);
    return x == y && static_cast<uint16_t>(i + 1) == j;
}

bool Arena::is_stack_addr(E e) const {
    const auto base = base_offset(e).first;
    if (!base) return false;
    const Node n = node(*base);
    return (n.op == Op::In || n.op == Op::Phi || n.op == Op::Out) && n.b == reg::SP;
}

uint32_t Arena::bits(E e) const {
    const Node n = node(e);
    switch (n.op) {
        case Op::Const: return static_cast<uint32_t>(std::bit_width(static_cast<uint16_t>(n.a)));
        case Op::In: case Op::Phi: case Op::Out: case Op::Vol: case Op::Long: return key_bits(n.b);
        case Op::Concat: case Op::Add16: return 16;
        case Op::IsZero: case Op::NotB: case Op::Bit: case Op::CarryAdd: case Op::HalfAdd: case Op::Borrow:
        case Op::HalfBorrow: case Op::CarryAdd16: case Op::HalfAdd16: case Op::DaaCarry:
            return 1;
        case Op::Pair: return 2;
        default: return 8;
    }
}

std::vector<E> Arena::symbols(std::span<const E> roots) const { return find_symbols(roots, true); }

std::vector<E> Arena::find_symbols(std::span<const E> roots, bool inside_reads) const {
    FxSet<E> seen;
    std::vector<E> out, stack(roots.rbegin(), roots.rend());
    while (!stack.empty()) {
        const E e = stack.back();
        stack.pop_back();
        if (!seen.insert(e)) continue;
        const Node n = node(e);
        if (is_symbol(n.op)) out.push_back(e);
        if (n.op == Op::Load && !inside_reads) continue;
        const int count = arity(n.op);
        if (count >= 3) stack.push_back(n.c);
        if (count >= 2) stack.push_back(n.b);
        if (count >= 1) stack.push_back(n.a);
    }
    return out;
}

std::optional<uint16_t> Arena::eval_with(E e, E sym, uint16_t val, FxMap<E, std::optional<uint16_t>>& memo) const {
    if (e == sym) return val;
    const Node n = node(e);
    if (n.op == Op::Const) return static_cast<uint16_t>(n.a);
    if (const auto* r = memo.get(e)) return *r;
    auto compute = [&]() -> std::optional<uint16_t> {
        const int count = arity(n.op);
        if (count == 0) return std::nullopt;
        const auto a = eval_with(n.a, sym, val, memo);
        if (!a) return std::nullopt;
        const auto b = count >= 2 ? eval_with(n.b, sym, val, memo) : std::optional(uint16_t{0});
        if (n.op == Op::Load) return rom_word(*a, b);
        const auto c = count >= 3 ? eval_with(n.c, sym, val, memo) : std::optional(uint16_t{0});
        if (!b || !c) return std::nullopt;
        return apply(n.op, *a, *b, *c);
    };
    const auto r = compute();
    memo.insert(e, r);
    return r;
}

std::optional<uint16_t> Arena::eval_env(E e, std::span<const Pin> env) const {
    const Node n = node(e);
    if (n.op == Op::Const) return static_cast<uint16_t>(n.a);
    for (const auto& [pinned, v] : env) {
        if (pinned == e) return v;
    }
    const int count = arity(n.op);
    if (count == 0) return std::nullopt;
    const auto a = eval_env(n.a, env);
    if (!a) return std::nullopt;
    if (n.op == Op::Load) return rom_word(*a, in_switchable(*a) ? eval_env(n.b, env) : std::nullopt);
    const auto b = count >= 2 ? eval_env(n.b, env) : std::optional(uint16_t{0});
    if (!b) return std::nullopt;
    const auto c = count >= 3 ? eval_env(n.c, env) : std::optional(uint16_t{0});
    if (!c) return std::nullopt;
    return apply(n.op, *a, *b, *c);
}

bool is_register_pair(const Node& hi, const Node& lo) {
    return (hi.op == Op::In || hi.op == Op::Phi || hi.op == Op::Out) && hi.op == lo.op && hi.a == lo.a && hi.c == lo.c &&
           (hi.b == reg::B || hi.b == reg::D || hi.b == reg::H) && lo.b == hi.b + 1;
}

void Arena::write(E e, int prec, const Namer& name, std::string& out) const {
    static constexpr const char* ELLIPSIS = "\xE2\x80\xA6";
    if (out.size() > 600) {
        if (!out.ends_with(ELLIPSIS)) out += ELLIPSIS;
        return;
    }
    const Node n = node(e);
    /// Write something that binds as tightly as `p`.
    auto grouped = [&](int p, auto&& body) {
        if (p < prec) out += '(';
        body();
        if (p < prec) out += ')';
    };
    auto infix = [&](E a, const char* op, E b, int p) {
        grouped(p, [&] {
            write(a, p, name, out);
            out += op;
            write(b, p + 1, name, out);
        });
    };
    auto shifted = [&](const char* op) {
        grouped(5, [&] {
            write(n.a, 5, name, out);
            out += op;
        });
    };
    auto call = [&](const char* f) {
        out += f;
        out += '(';
        const E kids[] = {n.a, n.b, n.c};
        int count = arity(n.op);
        if (count == 3 && is(n.c, 0)) count = 2;
        for (int i = 0; i < count; i++) {
            if (i > 0) out += ", ";
            write(kids[i], 0, name, out);
        }
        out += ')';
    };
    switch (n.op) {
        case Op::Const: append_value(out, n.a, n.a > 0xFF ? 4 : 2); return;
        case Op::Load:
            out += '[';
            write(n.a, 0, name, out);
            out += at_of(n.c) == SOMEWHERE ? "]_now" : "]@" + show_when(n.c);
            return;
        case Op::In: case Op::Phi: case Op::Out: case Op::Vol: case Op::Hw: case Op::Init: case Op::Long:
            out += name(e, n);
            return;
        case Op::Add: case Op::Add16: {
            const bool wide = n.op == Op::Add16;
            const auto v = as_const(n.b);
            if (v && *v >= (wide ? 0xFF00 : 0xC0)) {
                grouped(6, [&] {
                    write(n.a, 6, name, out);
                    out += " - ";
                    append_value(out, wide ? static_cast<uint16_t>(-*v) : static_cast<uint16_t>(0x100 - *v), 2);
                });
            } else if (n.a == n.b) {
                grouped(7, [&] {
                    write(n.a, 7, name, out);
                    out += " * 2";
                });
            } else {
                infix(n.a, " + ", n.b, 6);
            }
            return;
        }
        case Op::Sub: infix(n.a, " - ", n.b, 6); return;
        case Op::And: infix(n.a, " & ", n.b, 4); return;
        case Op::Xor: infix(n.a, " ^ ", n.b, 3); return;
        case Op::Or: infix(n.a, " | ", n.b, 2); return;
        case Op::Concat: {
            const Node hi = node(n.a), lo = node(n.b);
            if (is_register_pair(hi, lo)) {
                Node pair = hi;
                pair.b = KEY_PAIR + (hi.b - reg::B) / 2;
                out += name(e, pair);
            } else if (is(n.a, 0) && (lo.op == Op::Add || lo.op == Op::Sub || lo.op == Op::Shl)) {
                // A byte that went over $FF started again at 0. Say so, since the
                // sum around it does not.
                out += "lo(";
                write(n.b, 0, name, out);
                out += ')';
            } else if (is(n.a, 0)) {
                write(n.b, prec, name, out);
            } else if (hi.op == Op::Load && lo.op == Op::Load && follows(lo.a, hi.a) && at_of(lo.c) != SOMEWHERE &&
                       at_of(hi.c) != SOMEWHERE && copy_of(lo.c) && copy_of(lo.c) == copy_of(hi.c)) {
                out += "word[";
                write(lo.a, 0, name, out);
                out += "]@" + show_when(lo.c);
            } else {
                call("word");
            }
            return;
        }
        case Op::Shl: shifted(" << 1"); return;
        case Op::Shr: shifted(" >> 1"); return;
        case Op::Sra: shifted(" >>s 1"); return;
        case Op::IsZero: case Op::NotB: {
            const bool eq = n.op == Op::IsZero;
            const Node inner = eq ? n : node(n.a);
            if (inner.op == Op::IsZero) {
                const Node x = node(inner.a);
                const char* sign = eq ? " == " : " != ";
                grouped(1, [&] {
                    const auto v = x.op == Op::Add ? as_const(x.b) : std::nullopt;
                    if (v) {
                        write(x.a, 2, name, out);
                        out += sign;
                        append_value(out, (0x100 - *v) & 0xFF, 2);
                    } else if (x.op == Op::Sub) {
                        write(x.a, 2, name, out);
                        out += sign;
                        write(x.b, 2, name, out);
                    } else if (x.op == Op::Or && node(x.b).op == Op::Lo &&
                               node(x.a) == Node{Op::Hi, node(x.b).a, 0, 0}) {
                        write(node(x.b).a, 2, name, out);
                        out += sign;
                        out += "$0000";
                    } else {
                        write(inner.a, 2, name, out);
                        out += sign;
                        out += "$00";
                    }
                });
            } else if (inner.op == Op::Borrow && is(inner.c, 0)) {
                grouped(1, [&] {
                    write(inner.a, 2, name, out);
                    out += " >= ";
                    write(inner.b, 2, name, out);
                });
            } else {
                out += '!';
                write(n.a, 9, name, out);
            }
            return;
        }
        case Op::Bit:
            write(n.a, 9, name, out);
            out += '.' + std::to_string(as_const(n.b).value_or(0));
            return;
        case Op::Borrow: is(n.c, 0) ? infix(n.a, " < ", n.b, 1) : call("borrow"); return;
        case Op::Hi: call("hi"); return;
        case Op::Lo: call("lo"); return;
        case Op::Not: call("~"); return;
        case Op::Swap: call("swap"); return;
        case Op::Rlc: call("rlc"); return;
        case Op::Rrc: call("rrc"); return;
        case Op::Rl: call("rl"); return;
        case Op::Rr: call("rr"); return;
        case Op::Daa: call("daa"); return;
        case Op::PackF: call("flags"); return;
        case Op::Pair: call("pair"); return;
        case Op::CarryAdd: case Op::CarryAdd16: call("carry"); return;
        case Op::HalfAdd: case Op::HalfAdd16: call("half"); return;
        case Op::HalfBorrow: call("halfborrow"); return;
        case Op::DaaCarry: call("daacarry"); return;
    }
}

}  // namespace gblanes
