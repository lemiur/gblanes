// Tests of the parts everything else is built on.

#include "check.hpp"

#include "disk.hpp"
#include "expr.hpp"
#include "hash_map.hpp"
#include "liveness.hpp"
#include "pmap.hpp"
#include "ranges.hpp"
#include "state.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <memory>
#include <optional>

using namespace gblanes;

namespace {

using Conds = std::vector<std::pair<E, bool>>;

/// Build random trees and compare them, with constants filled in, to plain
/// arithmetic. Catches any simplification that changes a value.
void simplification_keeps_values() {
    uint64_t seed = 0x2545'F491'4F6C'DD1Dull;
    const auto rnd = [&](size_t n) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return static_cast<size_t>(seed >> 20) % n;
    };
    // A tree and the value it has to have.
    struct Sample {
        E e;
        uint16_t v;
    };
    const auto rom = std::make_shared<const Rom>(std::vector<uint8_t>(0x8000));
    for (int round = 0; round < 4000; round++) {
        Arena ar(rom);
        uint16_t vals[3];
        for (uint16_t& v : vals) v = static_cast<uint16_t>(rnd(256));
        std::vector<Sample> bytes, words, bits;
        const auto pick = [&](const std::vector<Sample>& from) { return from[rnd(from.size())]; };
        // Every other round builds lazy trees, which must evaluate to the same.
        const bool lazy = round % 2 == 1;
        const auto make = [&](Op op, Sample x, Sample y = {}, Sample z = {}) {
            const E e = lazy ? ar.make(op, x.e, y.e, z.e) : ar.mk(op, x.e, y.e, z.e);
            return Sample{e, apply(op, x.v, y.v, z.v)};
        };
        for (uint32_t k = 0; k < 3; k++) bytes.push_back({ar.sym(Op::In, 0, k, 0), vals[k]});
        bits.push_back({ar.k(0), 0});
        for (int n = 0; n < 3; n++) {
            const uint16_t some[] = {0, 1, 0x7F, 0x80, 0xFF, static_cast<uint16_t>(rnd(256))};
            const uint16_t k = some[rnd(6)];
            bytes.push_back({ar.k(k), k});
        }
        for (int n = 0; n < 14; n++) {
            const Sample a = pick(bytes), b = pick(bytes), c = pick(bits);
            switch (rnd(9)) {
                case 0: case 1: {
                    // The two halves of a 16-bit addition.
                    const Sample lo = make(Op::Add, a, b);
                    const Sample carry = make(Op::CarryAdd, a, b, bits[0]);
                    const Sample hi = make(Op::Add, pick(bytes), carry);
                    bytes.push_back(lo);
                    bytes.push_back(hi);
                    words.push_back(make(Op::Concat, hi, lo));
                    break;
                }
                case 2: {
                    // `add a, l; ld l, a; adc a, h; sub l; ld h, a`
                    const Sample lo = make(Op::Add, a, b);
                    const Sample carry = make(Op::CarryAdd, a, b, bits[0]);
                    const Sample sum = make(Op::Add, make(Op::Add, lo, pick(bytes)), carry);
                    const Sample hi = make(Op::Sub, sum, lo);
                    bytes.push_back(lo);
                    bytes.push_back(hi);
                    words.push_back(make(Op::Concat, hi, lo));
                    break;
                }
                case 3: {
                    // `sla l; rl h`
                    const Sample lo = make(Op::Shl, a);
                    const Sample top = make(Op::Bit, a, {ar.k(7), 7});
                    const Sample hi = make(Op::Rl, b, top);
                    bytes.push_back(hi);
                    words.push_back(make(Op::Concat, hi, lo));
                    break;
                }
                case 4: {
                    constexpr Op OPS[] = {Op::Add, Op::Sub, Op::And, Op::Or, Op::Xor};
                    bytes.push_back(make(OPS[rnd(5)], a, b));
                    break;
                }
                case 5: {
                    constexpr Op OPS[] = {Op::Not, Op::Swap, Op::Rlc, Op::Rrc, Op::Shl, Op::Shr, Op::Sra};
                    bytes.push_back(make(OPS[rnd(7)], a));
                    break;
                }
                case 6: {
                    constexpr Op OPS[] = {Op::CarryAdd, Op::HalfAdd, Op::Borrow, Op::HalfBorrow};
                    bits.push_back(make(OPS[rnd(4)], a, b, c));
                    break;
                }
                case 7: words.push_back(make(Op::Concat, a, b)); break;
                default:
                    if (!words.empty()) {
                        const Sample s = make(Op::Add16, words.back(), pick(words));
                        bytes.push_back(make(Op::Hi, s));
                        bytes.push_back(make(Op::Lo, s));
                        words.push_back(s);
                    }
            }
        }
        // What does hold must be possible, in any order and however much there is.
        Conds holds;
        for (const Sample& s : bits) holds.emplace_back(ar.eval(s.e), s.v == 1);
        for (size_t n = 0; n < holds.size(); n++) {
            check(ar.possible(holds), std::format("round {}: conditions that hold are called impossible", round));
            std::rotate(holds.begin(), holds.begin() + 1, holds.end());
        }
        for (const Sample& s : bits) {
            const auto truth = ar.as_const(ar.truth(s.e));
            check(!truth || *truth == s.v, std::format("round {}: wrong truth", round));
        }
        for (const auto* samples : {&bytes, &words, &bits}) {
            for (const Sample& s : *samples) {
                FxMap<E, E> memo;
                auto fill = [&](E, const Node& n) { return std::optional(ar.k(vals[n.b])); };
                const E simple = ar.eval(s.e);
                check(lazy || simple == s.e, "a simplified tree changed when it was evaluated");
                check(ar.eval(simple) == simple, "evaluating twice makes a difference");
                const auto got = ar.as_const(ar.subst(simple, memo, fill));
                check(got == s.v, std::format("round {}: tree {} should be {:X}", round, s.e, s.v));
                FxMap<E, E> lazy_memo;
                check(ar.number(ar.fill(s.e, lazy_memo, fill)) == s.v, "filling in a lazy tree gave another value");
            }
        }
    }
}

/// What no rule covers is found by trying every value.
void values_are_tried() {
    Arena ar(std::make_shared<const Rom>(std::vector<uint8_t>(0x8000)));
    const auto in = [&](Key k) { return ar.sym(Op::In, 0, k, 0); };
    const E a = in(reg::A), b = in(reg::B), h = in(reg::H), l = in(reg::L), carry = in(reg::FC), zero = ar.k(0);
    const auto with = [&](Op op, E x, uint16_t v) {
        const E y = ar.k(v);
        return ar.bin(op, x, y);
    };
    const auto less = [&](E x, uint16_t v) {
        const E y = ar.k(v);
        return ar.mk(Op::Borrow, x, y, zero);
    };
    const auto equal = [&](E x, uint16_t v) { return ar.un(Op::IsZero, with(Op::Sub, x, v)); };
    // Always the same number.
    check(ar.is(equal(with(Op::And, a, 0x1F), 0xFF), 0), "$1F masks out what $FF needs");
    check(ar.is(less(with(Op::And, a, 0x1F), 0x20), 1), "$1F is less than $20");
    check(ar.is(with(Op::And, ar.un(Op::Shl, a), 1), 0), "a shifted byte has no lowest bit");
    check(!ar.as_const(equal(a, 0xFF)), "$FF is possible");
    // Always the same as a part.
    const E low = with(Op::And, a, 0x0F);
    const E mixed = ar.bin(Op::Or, low, ar.un(Op::Swap, with(Op::And, b, 0x0F)));
    check(with(Op::And, mixed, 0x0F) == low, "the other half is masked out");
    check(with(Op::Bit, ar.bin(Op::Rl, a, carry), 0) == carry, "the lowest bit is the carry");
    // A flag is not exchanged for a byte with the same value.
    const E bit = with(Op::And, a, 1);
    check(ar.bits(with(Op::Bit, bit, 0)) == 1, "a flag became a byte");
    // The halves of a word stay halves, so that they still make a word.
    const E word = with(Op::Add16, ar.bin(Op::Concat, zero, with(Op::And, a, 0x0F)), 0x4010);
    const E high_half = ar.un(Op::Hi, word), low_half = ar.un(Op::Lo, word);
    check(ar.bin(Op::Concat, high_half, low_half) == word, "a word fell apart");
    check(ar.is(equal(high_half, 0x40), 1), "the high byte is known all the same");
    // So does a carry, until it is a condition.
    const E small = with(Op::And, l, 0x0F), ten = ar.k(0x10);
    const E over = ar.mk(Op::CarryAdd, small, ten, zero);
    const E sum = ar.bin(Op::Concat, ar.bin(Op::Add, h, over), with(Op::Add, small, 0x10));
    check(ar.node(sum).op == Op::Add16, "the bytes are not recognized as a word");
    check(!ar.as_const(over) && ar.is(ar.truth(over), 0), "$0F + $10 does not carry");
    // Conditions that rule each other out.
    const auto possible = [&](Conds c) { return ar.possible(c); };
    check(!possible({{less(a, 0x20), false}, {less(a, 0x10), true}}), "less than $10 and at least $20");
    check(possible({{less(a, 0x20), true}, {less(a, 0x10), false}}), "$10 to $1F");
    check(!possible({{equal(b, 6), true}, {equal(a, 5), true}, {ar.un(Op::IsZero, ar.bin(Op::Sub, a, b)), true}}),
          "it takes all three");
    check(possible({{equal(b, 6), true}, {equal(a, 5), true}, {ar.un(Op::IsZero, ar.bin(Op::Sub, a, b)), false}}),
          "all three");
    // Too much to try, but the solver can tell.
    const E many = ar.un(Op::IsZero, ar.bin(Op::Or, ar.bin(Op::Or, a, b), ar.bin(Op::Or, h, l)));
    check(!possible({{many, true}, {equal(a, 5), true}}), "not all of them are 0");
    check(possible({{many, false}, {equal(a, 5), true}}), "one is not 0");
    check(!possible({{equal(a, 6), true}, {many, true}, {equal(a, 5), true}}), "one byte can");
}

/// Trees stay as they were written until somebody asks for their value.
void trees_are_lazy() {
    Arena ar(std::make_shared<const Rom>(std::vector<uint8_t>(0x8000)));
    const E three = ar.k(3), five = ar.k(5);
    const E sum = ar.make(Op::Add, three, five);
    const auto name = [](E, const Node&) { return std::string("x"); };
    check(!ar.as_const(sum), "flattened without being read");
    check(ar.show(sum, name) == "$03 + $05", "shown as " + ar.show(sum, name));
    check(ar.number(sum) == 8, "wrong value");
    check(ar.show(sum, name) == "$03 + $05", "reading a tree changed it");
    const size_t before = ar.len();
    check(ar.number(sum) == 8 && ar.len() == before, "evaluated again");
}

/// Undoing a computation keeps what is still needed, under a new number.
void trials_leave_nothing_behind() {
    Arena ar(std::make_shared<const Rom>(std::vector<uint8_t>(0x8000)));
    const E in = ar.sym(Op::In, 0, 0, 0), one = ar.k(1);
    const E old = ar.make(Op::Add, in, one);
    for (int round = 0; round < 3; round++) {
        const size_t before = ar.len();
        ar.begin_trial();
        E e = old;
        for (uint16_t n = 0; n < 3000; n++) e = ar.make(n % 2 ? Op::Xor : Op::Add, e, ar.k(n & 0xFF));
        const E wanted = ar.make(Op::Sub, old, ar.k(77));
        const E address = ar.make(Op::Add16, ar.k(0xC000), wanted);
        const E cell = ar.sym(Op::Phi, 5, SYM | address, 0);
        ar.eval(old);
        const auto moved = ar.end_trial({cell, old});
        check(ar.len() - before <= 6, std::format("{} trees left over", ar.len() - before));
        const Node n = ar.node(moved.contains(cell) ? *moved.get(cell) : cell);
        const Node a = ar.node(n.b & ~SYM), w = ar.node(a.b);
        check(n.op == Op::Phi && n.a == 5 && a.op == Op::Add16 && ar.is(a.a, 0xC000), "wrong symbol");
        check(w.op == Op::Sub && w.a == old && ar.is(w.b, 77), "wrong tree");
        check(ar.make(Op::Add, in, one) == old, "an old tree is gone");
        check(ar.eval(old) < ar.len(), "a value points to a tree that is gone");
    }
}

/// A tree that is too deep to try every value is seen to be that without going down all of it.
void deep_trees_need_no_deep_stack() {
    Arena ar(std::make_shared<const Rom>(std::vector<uint8_t>(0x8000)));
    E deep = ar.sym(Op::In, 0, reg::A, 0);
    for (uint32_t n = 0; n < 200'000; n++) {
        const E cell = ar.sym(Op::Hw, 0xFF04, n, 0);
        deep = ar.bin(Op::Xor, deep, cell);
    }
    check(!ar.as_const(deep), "a tree of unknown values has become a number");
}

/// Arrays keep their contents and their place while they grow from memory into a
/// file, and new elements are zero.
void arrays_continue_on_disk() {
    const uint64_t files = Scratch::in_use();
    {
        DiskArray<uint64_t> a;
        a.push_back(0);
        const uint64_t* first = a.data();
        constexpr size_t COUNT = 5'000'000;  // 40 MB
        for (size_t i = 1; i < COUNT; i++) a.push_back(i * 0x9E37'79B9'7F4A'7C15ull);
        check(a.data() == first, "the array moved");
        check(Scratch::in_use() > files, "still in memory");
        for (size_t i = 0; i < COUNT; i++) check(a[i] == i * 0x9E37'79B9'7F4A'7C15ull, "wrong contents");
        a.truncate(10);
        a.resize(1000);
        check(a[9] != 0 && a[10] == 0 && a[999] == 0, "new elements are not zero");
        DiskArray<uint64_t> b = std::move(a);
        check(b[1] == 0x9E37'79B9'7F4A'7C15ull, "lost when moved");
    }
    check(Scratch::in_use() == files, "a file was left behind");
}

/// The solver agrees with trying all values, for every operator.
void the_solver_agrees_with_trying() {
    Arena ar(std::make_shared<const Rom>(std::vector<uint8_t>(0x8000)));
    uint32_t seed = 99;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    int impossible = 0, given_up = 0;
    for (int round = 0; round < 300; round++) {
        std::vector<E> bytes{ar.sym(Op::In, 0, reg::B, 0), ar.sym(Op::In, 0, reg::C, 0),
                             ar.k(static_cast<uint16_t>(next() & 0xFF))};
        std::vector<E> flags{ar.sym(Op::In, 1, reg::FC, 0)}, words{ar.k(static_cast<uint16_t>(next()))};
        const auto pick = [&](const std::vector<E>& from) { return from[next() % from.size()]; };
        for (int n = 0; n < 12; n++) {
            constexpr Op TWO[] = {Op::Add, Op::Sub, Op::And, Op::Or, Op::Xor};
            constexpr Op ONE[] = {Op::Not, Op::Swap, Op::Rlc, Op::Rrc, Op::Shl, Op::Shr, Op::Sra};
            constexpr Op CARRY[] = {Op::CarryAdd, Op::HalfAdd, Op::Borrow, Op::HalfBorrow};
            switch (next() % 9) {
                case 0: case 1: bytes.push_back(ar.make(TWO[next() % 5], pick(bytes), pick(bytes))); break;
                case 2: bytes.push_back(ar.make(ONE[next() % 7], pick(bytes))); break;
                case 3: bytes.push_back(ar.make(next() % 2 ? Op::Rl : Op::Rr, pick(bytes), pick(flags))); break;
                case 4: flags.push_back(ar.make(CARRY[next() % 4], pick(bytes), pick(bytes), pick(flags))); break;
                case 5: flags.push_back(ar.make(Op::IsZero, pick(bytes))); break;
                case 6: flags.push_back(ar.make(Op::Bit, pick(bytes), ar.k(static_cast<uint16_t>(next() % 8)))); break;
                case 7: words.push_back(ar.make(Op::Concat, pick(bytes), pick(bytes))); break;
                default: {
                    const E a = pick(words), b = pick(words);
                    words.push_back(ar.make(Op::Add16, a, b));
                    flags.push_back(ar.make(next() % 2 ? Op::CarryAdd16 : Op::HalfAdd16, a, b));
                    bytes.push_back(ar.make(next() % 2 ? Op::Hi : Op::Lo, words.back()));
                }
            }
        }
        std::vector<std::pair<E, bool>> conds;
        for (int n = 0; n < 3; n++)
            conds.emplace_back(flags[flags.size() - 1 - next() % std::min<size_t>(flags.size(), 4)], next() % 2 != 0);
        bool found = false;
        for (uint32_t v = 0; v < 1u << 17 && !found; v++) {
            const Pin env[] = {{bytes[0], static_cast<uint16_t>(v & 0xFF)},
                               {bytes[1], static_cast<uint16_t>(v >> 8 & 0xFF)},
                               {flags[0], static_cast<uint16_t>(v >> 16)}};
            found = std::all_of(conds.begin(), conds.end(),
                                [&](const auto& c) { return (*ar.eval_env(c.first, env) == 1) == c.second; });
        }
        const bool said = ar.solvable(conds);
        check(said || !found, "the solver calls something impossible that is not");
        impossible += !found;
        given_up += said && !found;
    }
    check(impossible > 20, std::format("only {} of the cases are impossible", impossible));
    check(given_up * 20 < impossible, std::format("gave up on {} of {}", given_up, impossible));
}

/// Sets that are made coarser keep the bits that all their numbers share, and never lose a
/// number.
void coarse_sets_keep_their_steps() {
    uint32_t seed = 4711;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    for (int round = 0; round < 2000; round++) {
        const uint32_t step = 1u << next() % 5;
        const auto some = [&](uint32_t count) {
            std::vector<uint16_t> v;
            const uint32_t start = next() & 0xFFFF;
            for (uint32_t i = 0; i < count; i++) v.push_back(static_cast<uint16_t>(start + (next() % 4096) * step));
            return v;
        };
        const auto a = some(1 + next() % 200), b = some(1 + next() % 200);
        Ranges x = Ranges::of(a), y = Ranges::of(b);
        x.coarsen(1 + next() % 40);
        if (next() % 2) y.coarsen(1 + next() % 40);
        for (const Ranges* r : {&x, &y}) check(r->list().size() == r->size(), "wrong size");
        check((x.common().mask & (step - 1)) == step - 1, "the step is lost");
        Ranges sum = x;
        sum.merge(y);
        sum.clip(static_cast<uint16_t>(sum.areas()));
        for (const uint16_t v : a) check(x.contains(v) && sum.contains(v), "a number is lost");
        for (const uint16_t v : b) check(y.contains(v) && sum.contains(v), "a number is lost");
        check(sum.list().size() == sum.size(), "wrong size of a sum");
    }
}

/// Drive the trie and a `std::map` with the same pseudo-random operations, on
/// single cells and on blocks.
void trie_behaves_like_a_map() {
    uint32_t seed = 12345;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    using Map = std::map<uint32_t, uint32_t>;
    using Value = PMap::Maybe;
    const auto find = [](const Map& m, uint32_t k) {
        const auto at = m.find(k);
        return at == m.end() ? Value() : Value({at->second & 1, at->second >> 1});
    };
    const auto fill = [](Map& m, uint32_t key, int size, std::optional<uint32_t> v) {
        for (uint32_t k = key; k < key + (1u << size); k++) {
            if (v) {
                m[k] = *v;
            } else {
                m.erase(k);
            }
        }
    };
    const size_t before = PMap::live_nodes();
    {
        PMap a, b;
        Map ma, mb;
        for (int i = 0; i < 20'000; i++) {
            const uint32_t r = next();
            const int size = (r >> 8) % 3 == 0 ? static_cast<int>(next() % 6) : 0;
            const uint32_t key = ((r & 1 ? 0x8000'0000 : 0) | next() % 300) >> size << size;
            const uint32_t val = next() % 4;
            PMap& p = r & 2 ? b : a;
            Map& m = r & 2 ? mb : ma;
            if ((r & 12) == 0) {
                p.erase(key, size);
                fill(m, key, size, std::nullopt);
            } else {
                p.put(key, size, {val & 1, val >> 1});
                fill(m, key, size, val);
            }
            if (i % 5'000 == 0) {
                b = a;
                mb = ma;
            }
            check(a.get(key) == find(ma, key), std::format("step {}: wrong value for {:X}", i, key));
            if (i % 50 != 0) continue;
            using Differences = std::map<uint32_t, std::pair<Value, Value>>;
            Differences got, want;
            a.diff(b, [&](uint32_t k, int n, Value x, Value y) {
                for (uint32_t c = k; c < k + (1u << n); c++) {
                    check(got.emplace(c, std::pair(x, y)).second, "key reported twice");
                }
            });
            for (const Map* map : {&ma, &mb}) {
                for (const auto& [k, _] : *map) {
                    if (find(ma, k) != find(mb, k)) want[k] = {find(ma, k), find(mb, k)};
                }
            }
            check(got == want, "wrong differences");
            check((a == b) == (ma == mb), "wrong equality");
            PMap both = a;
            both.overlay(b);
            Map all = mb;
            all.insert(ma.begin(), ma.end());
            // The same contents must give the same shape, however they came about.
            PMap again;
            for (const auto& [k, _] : all) again.insert(k, *find(all, k));
            check(both == again, "the shape depends on the history");
            Map seen;
            int blocks = 0;
            both.each([&](uint32_t k, int n, Content c) {
                fill(seen, k, n, c.id << 1 | c.kind);
                blocks++;
            });
            check(seen == all, "wrong overlay");
            check(all.empty() || blocks > 0, "no blocks");
            Map part;
            uint32_t covered = 0;
            both.within(0, 8, [&](uint32_t k, int n, Value c) {
                covered += 1u << n;
                if (c) fill(part, k, n, c->id << 1 | c->kind);
            });
            check(covered == 256 && part == Map(all.begin(), all.lower_bound(256)), "wrong part");
        }
    }
    check(PMap::live_nodes() == before, "nodes were leaked");
}

/// A cleared buffer, or one with a symbol for each cell, takes a single node.
/// Storing in a whole block of cells does the same as storing in each of them.
void banks_are_told_apart_in_blocks() {
    Leads leads;
    leads.banks.cart = 4;
    leads.banks.work = 8;
    uint32_t seed = 4711;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    for (int round = 0; round < 300; round++) {
        State one;
        const auto key = [&](int size) {
            constexpr uint8_t BANKS[] = {0, 1, 2, 3, Banks::ANY};
            constexpr uint16_t NEAR[] = {0x9FF0, 0xA000, 0xBFF0, 0xD000, 0xDFF0};
            const uint8_t bank = BANKS[next() % 5];
            return (mem_key(bank, NEAR[next() % 5]) + (next() & 15)) >> size << size;
        };
        for (int n = 0; n < 40; n++) {
            const int size = static_cast<int>(next() % 4);
            Key k = key(size);
            if (leads.banks.switched(k) && next() % 3 == 0) k = Banks::known(k);
            (next() & 1 ? one.mem : one.blurred).put(k, size, {1, next() % 5});
        }
        State other = one;
        const int size = static_cast<int>(next() % 15);
        const Key at = key(size);
        one.meet(leads, at, size);
        for (Key n = 0; n < Key{1} << size; n++) {
            if (leads.banks.switched(at + n)) other.meet(leads, at + n, [](Key) {});
        }
        // What stands for "blurred" does not matter, only where it is.
        const auto where = [](const PMap& cells) {
            PMap out;
            cells.each([&](Key k, int n, Content) { out.put(k, n, {1, 0}); });
            return out;
        };
        check(one.mem == other.mem && where(one.blurred) == where(other.blurred), std::format("${:X}, size {}", at, size));
    }
}
void runs_of_cells_are_stored_once() {
    const size_t before = PMap::live_nodes();
    PMap a;
    for (uint32_t k = 0; k < 4096; k++) a.insert(0x0100'C000 + k, {7, 42});
    check(PMap::live_nodes() == before + 1, std::format("{} nodes", PMap::live_nodes() - before));
    PMap b = a;
    b.insert(0x0100'C123, {0, 1});
    check(PMap::live_nodes() <= before + 40, "changing a cell is expensive");
    b.insert(0x0100'C123, {7, 42});
    check(a == b && PMap::live_nodes() <= before + 2, "the run did not grow back together");
}

/// Drive the hash map and a `std::map` with the same operations, removals
/// included.
void hash_map_behaves_like_a_map() {
    uint32_t seed = 777;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    for (const uint32_t range : {3u, 10u, 40u, 700u}) {
        FxMap<uint32_t, uint32_t> h;
        std::map<uint32_t, uint32_t> m;
        for (uint32_t i = 0; i < 30'000; i++) {
            const uint32_t key = next() % range;
            switch (next() % 5) {
                case 0: case 1: check(h.erase(key) == (m.erase(key) > 0), "wrong result of erase"); break;
                case 2: h.insert(key, i), m[key] = i; break;
                case 3: h[key] += i, m[key] += i; break;
                default: {
                    const uint32_t* v = h.get(key);
                    check(v ? m.contains(key) && m[key] == *v : !m.contains(key), "wrong value");
                }
            }
            check(h.size() == m.size(), "wrong size");
        }
        std::map<uint32_t, uint32_t> seen;
        for (const auto& [k, v] : h) check(seen.emplace(k, v).second, "key seen twice");
        check(seen == m, "wrong contents");
        const auto copy = h;
        h.clear();
        check(h.empty() && copy.size() == m.size(), "a copy is not independent");
    }
}

/// The order entries come out in decides how trees are numbered, and with that
/// the output. These are the orders Rust's `HashMap` gives.
void hash_map_order_is_fixed() {
    const auto keys = [](const std::vector<uint32_t>& in) {
        FxSet<uint32_t> s;
        for (const uint32_t k : in) s.insert(k);
        std::string out;
        for (const uint32_t k : s) out += std::format("{} ", k);
        return out;
    };
    std::vector<uint32_t> cells;
    for (uint32_t n = 0; n < 20; n++) cells.push_back(0x0100'C000 + n * 3);
    const std::string small =
        "1 2 3 ";
    const std::string large =
        "16826368 16826383 16826413 16826398 16826374 16826392 16826419 16826389 "
        "16826407 16826416 16826371 16826380 16826401 16826410 16826425 16826404 "
        "16826386 16826422 16826377 16826395 ";
    check(keys({1, 2, 3}) == small, "small: " + keys({1, 2, 3}));
    check(keys(cells) == large, "cells: " + keys(cells));
}

/// Which banks can be at $4000, going by the rules for each controller.
void banks_are_those_of_the_controller() {
    const auto cartridge = [](uint8_t type, size_t banks) {
        std::vector<uint8_t> image(banks * 0x4000);
        image[0x147] = type;
        return Rom(std::move(image));
    };
    constexpr uint8_t NONE = 0x00, MBC1 = 0x01, MBC2 = 0x05, MBC3 = 0x11, MBC5 = 0x19;
    for (const uint8_t type : {NONE, MBC1, MBC2, MBC3, MBC5}) {
        const size_t most = type == NONE ? 2 : type == MBC2 ? 16 : type == MBC5 ? 512 : 128;
        for (size_t banks = 2; banks <= most; banks *= 2) {
            const Rom rom = cartridge(type, banks);
            std::vector<bool> selected(banks);
            for (uint32_t regs = 0; regs < 0x10000; regs++) selected[rom.effective_bank(static_cast<uint16_t>(regs))] = true;
            for (uint16_t b = 0; b < banks; b++) {
                const std::string which = std::format("{}, bank {} of {}", name_of(rom.mbc), b, banks);
                check(rom.can_map(b) == selected[b], which + ": can_map is wrong");
                const auto [lo, hi] = rom.bank_regs(b);
                check(!selected[b] || rom.effective_bank(lo, hi) == b, which + ": its registers select another one");
            }
            // A 0 counts as 1 before the upper bits are cut off.
            const size_t numbers = type == MBC1 ? 32 : type == MBC2 ? 16 : 128;
            const bool zero = type == MBC5 || (type != NONE && banks < numbers);
            check(rom.can_map(0) == zero, std::format("{}, {} banks: bank 0", name_of(rom.mbc), banks));
        }
    }
    const Rom large = cartridge(MBC1, 128);
    constexpr uint16_t SKIPPED[] = {0x20, 0x40, 0x60};
    for (const uint16_t b : SKIPPED) check(!large.can_map(b), "MBC1 selects the next bank instead");
    check(!large.can_map(128), "there is no such bank");
}

/// `Wiring` has to name everything that an instruction makes something of, and nothing else. So change
/// one thing at a time and see what comes out differently.
void instructions_use_what_their_wiring_says() {
    std::vector<uint8_t> bytes(0x8000);
    bytes[0x100] = 0x18, bytes[0x101] = 0xFE;
    Analyzer a(Rom(std::move(bytes)), Options{});
    a.run_passes();
    uint32_t seed = 815;
    const auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    const auto some = [&] {
        constexpr uint8_t NEAR[] = {0x00, 0x01, 0x0F, 0x10, 0x7F, 0x80, 0x99, 0xFF};
        const uint32_t n = next();
        return static_cast<uint8_t>(n % 3 == 0 ? n >> 8 : NEAR[n >> 8 & 7]);
    };
    // The registers and flags, and then the byte at the address and the one behind it.
    constexpr uint32_t FIRST = reg::FC + 1, SECOND = FIRST + 1, ALL = SECOND + 1;
    using Values = std::array<uint8_t, ALL>;
    const auto is_flag = [](uint32_t x) { return x >= reg::FZ && x < FIRST; };
    for (uint32_t op = 0; op < 0x200; op++) {
        Instr i;
        i.op = static_cast<uint8_t>(op);
        i.cb = op > 0xFF;
        const Wiring& w = wiring_of(i);
        // `stop` and `halt` wait, and `$CB` is only a half.
        if (i.flow().kind != Flow::Next || op == 0x10 || op == 0x76 || op == 0xCB) continue;
        // For each thing: what it was seen to depend on, and what the wiring says.
        std::array<uint32_t, ALL> seen{}, said{};
        for (uint32_t x = 0; x < ALL; x++) said[x] = 1u << x;
        const auto to_bits = [](uint32_t named, bool stored) {
            uint32_t all = named & ((1u << FIRST) - 1);
            if ((named & (stored ? Wiring::STORED : Wiring::READ)) != 0) all |= 1u << FIRST;
            if ((named & (stored ? Wiring::STORED_NEXT : Wiring::READ_NEXT)) != 0) all |= 1u << SECOND;
            return all;
        };
        for (uint8_t n = 0; n < w.count; n++) {
            for (uint32_t x = 0; x < ALL; x++) {
                if ((to_bits(w.parts[n].to, true) >> x & 1) != 0) said[x] = to_bits(w.parts[n].from, false);
            }
        }
        // Some things are rare, such as a lower half that decides about the carry of the upper one.
        for (int round = 0; round < 40 || (round < 20000 && seen != said); round++) {
            Values before{};
            for (uint32_t x = 0; x < ALL; x++) before[x] = is_flag(x) ? next() >> 9 & 1 : some();
            // Each address is in work RAM or high RAM. What it is made of stays as it is.
            uint32_t fixed = 0;
            const auto point = [&](uint32_t high, uint32_t low) {
                before[high] = 0xC1;
                fixed = 1u << high | 1u << low;
            };
            i.imm = some();
            const uint16_t sp = static_cast<uint16_t>(0xC002 | (some() & 0x0F) << 8 | some());
            uint16_t at = 0;
            switch (w.at) {
                case Wiring::Bc: point(reg::B, reg::C); break;
                case Wiring::De: point(reg::D, reg::E); break;
                case Wiring::Hl: point(reg::H, reg::L); break;
                case Wiring::HighC: before[reg::C] = 0x90, fixed = 1u << reg::C, at = 0xFF90; break;
                case Wiring::HighOperand: i.imm = 0x90, at = 0xFF90; break;
                case Wiring::Operand: i.imm = at = 0xC3FE; break;
                case Wiring::Push: at = static_cast<uint16_t>(sp - 2); break;
                case Wiring::Pop: at = sp; break;
                case Wiring::Nowhere: at = 0xC500; break;
            }
            if (fixed != 0 && at == 0) {
                const uint32_t high = w.at == Wiring::Bc ? reg::B : w.at == Wiring::De ? reg::D : reg::H;
                at = static_cast<uint16_t>(before[high] << 8 | before[high + 1]);
            }
            const auto run = [&](const Values& from) {
                Arena& ar = a.ar;
                State st = State::at_reset(ar, false);
                for (Key r = 0; r < FIRST; r++) st.r[r] = ar.k(from[r]);
                st.r[reg::SP] = ar.k(sp);
                const Origin origin = a.origin(0);
                for (uint16_t n = 0; n < 2; n++) st.set(ar, origin, mem_key(0, static_cast<uint16_t>(at + n)), ar.k(from[FIRST + n]));
                Log log;
                Env env = a.env(0, 0, loc(0, 0x200), log);
                st.exec(env, i);
                Values out{};
                for (uint32_t x = 0; x < ALL; x++) {
                    const Key k = x < FIRST ? x : mem_key(0, static_cast<uint16_t>(at + x - FIRST));
                    const auto v = ar.number(st.get(ar, origin, false, a.leads, k));
                    // The code that pops something forgets the cells.
                    check(v || w.at == Wiring::Pop, std::format("op {:03X} leaves something unknown in {}", op, x));
                    out[x] = static_cast<uint8_t>(v.value_or(from[x]));
                }
                return out;
            };
            const Values plain = run(before);
            for (uint32_t y = 0; y < ALL; y++) {
                Values changed = before;
                changed[y] ^= is_flag(y) ? 1 : static_cast<uint8_t>(some() | 1);
                // With another address it is about another byte.
                if ((fixed >> y & 1) != 0) continue;
                const Values other = run(changed);
                for (uint32_t x = 0; x < ALL; x++) {
                    if (plain[x] != other[x]) seen[x] |= 1u << y;
                }
            }
            for (uint32_t x = 0; x < ALL; x++) {
                if ((fixed >> x & 1) == 0) continue;
                // These are only looked at where they stay the same or count.
                seen[x] |= said[x] & fixed;
                for (uint32_t y = 0; y < ALL; y++) seen[y] |= said[y] & 1u << x;
            }
        }
        for (uint32_t x = 0; x < ALL; x++) {
            check(seen[x] == said[x], std::format("op {:03X}: {} depends on {:X}, not on {:X}", op, x, seen[x], said[x]));
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    return run_tests({{"coarse_sets_keep_their_steps", coarse_sets_keep_their_steps},
                      {"banks_are_those_of_the_controller", banks_are_those_of_the_controller},
                      {"the_solver_agrees_with_trying", the_solver_agrees_with_trying},
                      {"simplification_keeps_values", simplification_keeps_values},
                      {"values_are_tried", values_are_tried},
                      {"trees_are_lazy", trees_are_lazy},
                      {"trials_leave_nothing_behind", trials_leave_nothing_behind},
                      {"deep_trees_need_no_deep_stack", deep_trees_need_no_deep_stack},
                      {"arrays_continue_on_disk", arrays_continue_on_disk},
                      {"trie_behaves_like_a_map", trie_behaves_like_a_map},
                      {"banks_are_told_apart_in_blocks", banks_are_told_apart_in_blocks},
                      {"runs_of_cells_are_stored_once", runs_of_cells_are_stored_once},
                      {"hash_map_behaves_like_a_map", hash_map_behaves_like_a_map},
                      {"hash_map_order_is_fixed", hash_map_order_is_fixed},
                      {"instructions_use_what_their_wiring_says", instructions_use_what_their_wiring_says}},
                     argc, argv);
}
