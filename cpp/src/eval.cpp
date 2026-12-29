// Working out which numbers an AST can stand for.
//
// Symbols are replaced by their definitions, one alternative at a time and all
// symbols of a scope or call together, so that values which belong to the same
// path stay paired. Conditions collected along the way discard alternatives that
// contradict them. What is left at the end is either a number or an unknown
// input; a lone 8-bit unknown is tried with every value it can have.

#include "analysis.hpp"

#include <algorithm>
#include <bitset>
#include <deque>
#include <format>
#include <numeric>
#include <unordered_map>
#include <utility>

namespace gblanes {

namespace {

/// Trees that grow beyond this while being filled in are given up on.
constexpr uint16_t MAX_TREE = 600;
/// Conditions larger than this are ignored; they rarely decide anything.
constexpr uint16_t MAX_COND = 60;
/// A cell with more stored values than this counts as unknown.
constexpr size_t MAX_STORED = 64;
/// The same for two neighboring cells that hold one number.
constexpr size_t MAX_PAIRS = 512;

}  // namespace

/// Up to three trees to evaluate together, under some conditions.
///
/// Its symbols are in frames (see `Arena::frame_of`). All symbols in one frame are seen from
/// one point in time, during one run of one routine. Going back over a jump or a call moves
/// that point. What was read after it then goes to a frame of its own, because the same
/// instruction may have run before it as well.
struct Analyzer::Alternative {
    std::array<E, 4> slots{};
    size_t count = 0;
    /// Behind those trees is one more, which has to be 1: `Analyzer::assumption`.
    bool checked = false;
    Conds conds;
    struct Frame {
        /// The routine that it is about, if that is known.
        FuncId func = NOBODY;
        /// How many calls deeper than the frame it was entered from.
        uint32_t depth = 0;
        /// The call that it was entered through, if it was entered from its end.
        SiteId site = NOBODY;
        /// The frame of the caller, while that is still seen from the time of the call.
        uint32_t outer = NOBODY;
        /// The scope that it is seen from, if that is known.
        ScopeId at = NOBODY;
    };
    using Entered = std::vector<std::pair<SiteId, uint32_t>>;
    Entered entered() const {
        Entered out;
        for (const Frame& x : frames) out.emplace_back(x.site, x.outer);
        return out;
    }
    /// Frame `n` moves further back in time.
    void moves(uint32_t n) {
        for (Frame& x : frames) {
            if (x.outer == n) x.outer = NOBODY;
        }
    }
    std::vector<Frame> frames{Frame{}};
    /// The table that the slot is in, or 0: see `Solved::starts`.
    uint16_t start = 0;
    /// It depends on how often a loop went around that was left before: see `Solved::rounds`.
    bool some_round = false;

    /// The trees in question.
    std::span<E> asked() { return std::span(slots).first(count); }
    std::span<const E> asked() const { return std::span(slots).first(count); }
    /// All of them.
    std::span<E> trees() { return std::span(slots).first(count + checked); }
    std::span<const E> trees() const { return std::span(slots).first(count + checked); }
};

Stores Analyzer::stores() {
    Stores out;
    for (const ScopeId s : live_scopes()) {
        for (const auto& [k, e] : sc[s].writes) out[k].push_back(ar.eval(e));
    }
    for (const auto& [k, vals] : run_writes) {
        for (const uint8_t v : vals) out[k].push_back(ar.k(v));
    }
    for (auto& [_, vals] : out) sort_unique(vals);
    in_banks.clear();
    in_tasks.clear();
    for (const auto& [k, vals] : out) {
        if (leads.banks.switched(k)) in_banks.insert(k, vals);
        if (others_write.contains(k)) in_tasks.insert(k, vals);
    }
    return out;
}

/// Which interrupt handlers run each scope, themselves or in what they call. Without `guess`, only
/// what they reach without one.
FxMap<ScopeId, uint8_t> Analyzer::run_by_handlers(bool guess) const {
    FxMap<ScopeId, uint8_t> out;
    for (const Func& x : f) {
        if (x.kind.tag != Kind::Interrupt || x.retired) continue;
        const uint8_t bit = static_cast<uint8_t>(1u << x.kind.n);
        std::vector<ScopeId> todo{x.first()};
        while (!todo.empty()) {
            const ScopeId s = todo.back();
            todo.pop_back();
            if (!sc[s].entry) continue;
            uint8_t& who = out[s];
            if ((who & bit) != 0) continue;
            who |= bit;
            const auto counts = [&](Loc from, ScopeId to) {
                return guess || ((sc[s].unsure || !sc[to].unsure) && proof_of(s, from, sc[to].loc) != Proof::Guess);
            };
            for (const Edge& e : sc[s].succ) {
                if (!e.dead && counts(e.from, e.to)) todo.push_back(e.to);
            }
            for (const SiteId site : sc[s].sites) {
                for (const FuncId g : sites[site].callees) {
                    if (counts(sites[site].loc, f[g].first())) todo.push_back(f[g].first());
                }
            }
        }
    }
    return out;
}

uint8_t Analyzer::arriving(ScopeId s, std::span<const uint16_t> exposed) const {
    unsigned all = 0;
    for (const uint16_t x : exposed) all |= x;
    const unsigned who = (all & 0xFF) | (f[sc[s].func].ime_on ? all >> 8 : 0);
    // What the program has stored in `IE` last says nothing if a handler changes it.
    return who != 0 && handlers.writers.contains(mem_key(0, 0xFFFF)) ? handlers.enabled : static_cast<uint8_t>(who & 0x1F);
}

std::vector<Analyzer::WildPair> Analyzer::wild_pairs(ScopeId s) const {
    std::vector<WildPair> out;
    const auto& wild = sc[s].wild_values;
    const auto& exposed = sc[s].between.wild_exposed;
    for (size_t i = 0; i < wild.size(); i++) {
        size_t first = 0, end = std::min(wild.size(), i + 3);
        for (const auto& cut : sc[s].between.cuts) {
            if (cut.wild <= i) first = cut.wild;
            else end = std::min<size_t>(end, cut.wild);
        }
        for (const bool low : {true, false}) {
            const auto is_other = [&](size_t n) {
                return low ? ar.follows(wild[i].first, wild[n].first) : ar.follows(wild[n].first, wild[i].first);
            };
            std::optional<size_t> with;
            for (size_t n = i; n-- > first && n + 2 >= i && !with;) {
                if (is_other(n)) with = n;
            }
            if (!with) continue;
            bool over = false;
            for (size_t n = i + 1; n < end; n++) over = over || wild[n].first == wild[i].first || is_other(n);
            const size_t from = std::min(*with, exposed.size()), to = std::min(i, exposed.size());
            out.push_back({low ? i : *with, low ? *with : i, over, arriving(s, std::span(exposed).subspan(from, to - from))});
        }
    }
    return out;
}

/// Pointers and addresses are written in halves. Find out which halves are there at the
/// same time when something looks: the code itself, what it calls, what comes after it, or
/// an interrupt handler.
Words Analyzer::words() {
    Words out;
    for (const auto& [k, all] : run_words) {
        if (!can_be_word(k)) continue;
        for (const uint16_t w : all) {
            stored_words.insert(w);
            const E lo = ar.k(w & 0xFF);
            const E hi = ar.k(w >> 8);
            out.together[k].emplace_back(lo, hi);
        }
    }
    const auto by_handlers = run_by_handlers(), surely = run_by_handlers(false);
    for (const auto& [s, who] : by_handlers) {
        out.run_by[sc[s].func] |= who;
        for (size_t n = 0; n < out.read.size(); n++) {
            if ((who >> n & 1) == 0) continue;
            for (const Key k : sc[s].reads) out.read[n].insert(leads.banks.any(k), {1, 0});
            for (const auto& [_, addr] : sc[s].wild_reads) {
                if (const PMap* cells = leads.of(addr)) out.read[n].overlay(*cells);
            }
        }
    }
    FxMap<Key, std::vector<Half>> halves;
    for (const ScopeId s : live_scopes()) {
        if (sc[s].dead) continue;
        const auto& writes = sc[s].writes;
        const Between& between = sc[s].between;
        for (const auto& x : between.whole) {
            auto& list = out.whole[x.at];
            if (!contains(list, x.when)) list.push_back(x.when);
        }
        const uint8_t* handler = by_handlers.get(s);
        const uint32_t* unsure = doubt.get(s);
        // Where a cell or one next to it is stored to again.
        std::vector<std::array<size_t, 2>> later(writes.size());
        FxMap<Key, size_t> where;
        for (size_t i = writes.size(); i-- > 0;) {
            const Key k = writes[i].first;
            const auto at = [&](Key x) {
                const size_t* n = where.get(x);
                return n ? *n : writes.size();
            };
            later[i] = {std::min(at(k), at(k + 1)), std::min(at(k), at(k - 1))};
            where.insert(k, i);
        }
        for (size_t i = 0; i < writes.size(); i++) {
            const auto [k, e] = writes[i];
            const E mine = ar.eval(e);
            // No other code of the program runs in this part of the scope.
            size_t first = 0, end = writes.size();
            for (const auto& cut : between.cuts) {
                if (cut.writes <= i) first = cut.writes;
                else end = std::min<size_t>(end, cut.writes);
            }
            for (const bool low : {true, false}) {
                const Key at = low ? k : k - 1, other = low ? k + 1 : k - 1;
                if (!can_be_word(at)) continue;
                // The other half, if it was stored right before this one.
                std::optional<size_t> with;
                for (size_t n = i; n-- > first && n + 2 >= i && !with;) {
                    if (writes[n].first == other) with = n;
                }
                const size_t next = std::min(later[i][low ? 0 : 1], end);
                const bool looks = std::any_of(between.looks.begin(), between.looks.end(), [&](const auto& x) {
                    if (x.first <= i || x.first > next) return false;
                    const PMap* cells = is_sym(x.second) ? leads.of(x.second & ~SYM) : nullptr;
                    return x.second == k || (cells && cells->contains(leads.banks.any(k)));
                });
                const bool alone = !with && (next == end || next > i + 2);
                const E theirs = with ? ar.eval(writes[*with].second) : 0;
                Words::Stored now{std::nullopt, std::nullopt, 0, 0};
                (low ? now.low : now.high) = mine;
                if (with) (low ? now.high : now.low) = theirs;
                // If the next store follows at once, only a handler can see what there is until then.
                const bool visible = alone || next == end || looks;
                const auto exposed = std::span(between.exposed);
                const uint8_t before = with ? arriving(s, exposed.subspan(*with, i - *with)) : uint8_t{0};
                const uint8_t after = arriving(s, exposed.subspan(i, next - i));
                if (before != 0 || (!visible && after != 0)) halves[at].push_back({now.low, now.high, low, before, after, visible});
                if (!visible) continue;
                if (with) {
                    const E w = ar.bin(Op::Concat, *now.high, *now.low);
                    if (const auto v = ar.as_const(w)) {
                        stored_words.insert(*v);
                        out.numbers[at].push_back({*v, s, unsure && *unsure < GUESS});
                    }
                    auto& list = out.together[at];
                    if (!contains(list, std::pair(*now.low, *now.high))) list.emplace_back(*now.low, *now.high);
                } else {
                    auto& list = (low ? out.without_next : out.without_previous)[k];
                    if (!contains(list, mine)) list.push_back(mine);
                }
                if (handler) {
                    auto& list = out.by_handlers[at];
                    now.who = *handler;
                    if (const uint8_t* sure = surely.get(s)) now.surely = *sure;
                    if (!contains(list, now)) list.push_back(now);
                }
            }
        }
    }
    // Single bytes that are stored through pointers. For each address: the words that it can hit,
    // and where. The cell before a word counts, too.
    enum Where : uint8_t { BEFORE = 1, LOW = 2, HIGH = 4 };
    std::unordered_map<E, std::vector<std::pair<Key, uint8_t>>> hits;
    const auto hit_by = [&](E addr) -> const std::vector<std::pair<Key, uint8_t>>& {
        const auto [at, fresh] = hits.try_emplace(addr);
        const PMap* cells = fresh ? leads.of(addr) : nullptr;
        if (!cells) return at->second;
        for (const auto& [k, _] : out.together) {
            unsigned where = 0;
            for (unsigned n = 0; n < 3; n++) where |= cells->contains(plain_cell(static_cast<uint16_t>(k - 1 + n))) ? 1u << n : 0u;
            if (where != 0) at->second.emplace_back(k, static_cast<uint8_t>(where));
        }
        return at->second;
    };
    const auto add = [&](FxMap<Key, std::vector<E>>& to, Key k, E v) {
        auto& list = to[k];
        const E e = ar.eval(v);
        if (!contains(list, e)) list.push_back(e);
    };
    for (const ScopeId s : live_scopes()) {
        const auto& wild = sc[s].wild_values;
        if (sc[s].dead || wild.empty()) continue;
        // Whether it is known well enough what a pointer hits, and it is no loop that goes on to
        // other cells before anything else runs.
        const auto one_place = [&](E addr) {
            const Pointer* p = pointers.get({s, addr});
            if (!p || !p->narrow) return false;
            const auto from = ar.symbols(addr);
            return std::none_of(from.begin(), from.end(), [&](E e) {
                const Node n = ar.node(e);
                if (n.op != Op::Phi || !sc[n.a].loop) return false;
                const auto& body = sc[n.a].loop->body;
                return body.contains(s) && std::all_of(body.begin(), body.end(), [&](ScopeId x) { return sc[x].sites.empty() && sc[x].halts.empty(); });
            });
        };
        FxSet<size_t> paired;
        for (const WildPair& p : wild_pairs(s)) {
            paired.insert(p.low);
            paired.insert(p.high);
            // Two bytes can also hit one half, and the cell before the word or after it.
            const auto& words = hit_by(wild[p.low].first);
            // At the end of a copy of RAM the second byte goes to another cell than the next one.
            const auto& next = hit_by(wild[p.high].first);
            if (p.over || (words.empty() && next.empty()) || !one_place(wild[p.low].first)) continue;
            for (const auto& [k, where] : words) {
                if ((where & BEFORE) != 0) add(out.either[0], k, wild[p.high].second);
                if ((where & HIGH) != 0) add(out.either[1], k, wild[p.low].second);
            }
            for (const auto& [k, where] : next) {
                if ((where & LOW) != 0) add(out.either[0], k, wild[p.high].second);
            }
        }
        for (size_t i = 0; i < wild.size(); i++) {
            if (paired.contains(i)) continue;
            const auto& words = hit_by(wild[i].first);
            if (words.empty()) continue;
            const bool one = one_place(wild[i].first);
            // One right beside it can be for the other half, as in `ld [de], a` with `inc e`.
            const auto either_hits = [&](Key k) {
                k = leads.banks.any(k);
                for (size_t n = i < 2 ? 0 : i - 2; n < std::min(i + 3, wild.size()); n++) {
                    const PMap* theirs = leads.of(wild[n].first);
                    if (theirs && theirs->contains(k)) return true;
                }
                return false;
            };
            for (const auto& [k, where] : words) {
                for (const Key n : {0, 1}) {
                    if ((where & (n == 0 ? LOW : HIGH)) == 0) continue;
                    if (!either_hits(n == 0 ? k + 1 : k)) add(out.by_pointer[n], k, wild[i].second);
                    else if (one) add(out.either[n], k, wild[i].second);
                }
            }
        }
    }
    find_mixed(out, halves);
    return out;
}

uint8_t Analyzer::read_by(const Words& words, Key k) const {
    unsigned who = 0;
    for (size_t n = 0; n < words.read.size(); n++) {
        const auto reads = [&](Key x) { return words.read[n].contains(leads.banks.any(x)); };
        if (reads(k) && reads(k + 1)) who |= 1u << n;
    }
    return static_cast<uint8_t>(who);
}

uint8_t Analyzer::stored_by(Key k) const {
    return handlers.write(leads.banks, k) & handlers.write(leads.banks, k + 1);
}

bool Analyzer::in_a_task(Key k) const {
    if (in_tasks.empty()) return false;
    const auto either = {k, k + 1};
    return std::any_of(either.begin(), either.end(), [&](Key x) {
        const auto all = leads.banks.alike(x);
        return std::any_of(all.begin(), all.end(), [&](Key y) { return in_tasks.contains(y); });
    });
}

/// Where a word can be made of halves that do not belong together, because an interrupt or
/// another task comes between two stores or two reads. If a handler stores only one half, what
/// that makes really is there, and is among the other words.
void Analyzer::find_mixed(Words& out, const FxMap<Key, std::vector<Half>>& halves) const {
    static const std::vector<Half> none;
    for (const auto& [k, pairs] : out.together) {
        const auto* list_of_halves = halves.get(k);
        const std::vector<Half>& mine = list_of_halves ? *list_of_halves : none;
        const uint8_t storing = stored_by(k), reading = mine.empty() ? uint8_t{0} : read_by(out, k);
        const bool tasks = in_a_task(k);
        if (mine.empty() && storing == 0 && !tasks) continue;
        // Everything that one half can be.
        std::array<std::vector<E>, 2> all, by_pointer;
        std::array<FxSet<E>, 2> alone;
        for (Key n = 0; n < 2; n++) {
            for (const E e : in_any_bank(loose, k + n)) by_pointer[n].push_back(ar.eval(e));
            all[n] = by_pointer[n];
            for (const uint8_t v : in_any_bank(run_writes, k + n)) all[n].push_back(ar.k(v));
            if (const auto* list = (n == 0 ? out.without_next : out.without_previous).get(k + n)) alone[n].insert_all(*list);
            if (const auto* list = out.by_pointer[n].get(k)) alone[n].insert_all(*list);
        }
        FxSet<std::pair<E, E>> known;
        for (const auto& x : pairs) {
            known.insert(x);
            all[0].push_back(x.first);
            all[1].push_back(x.second);
        }
        for (auto& list : all) sort_unique(list);
        // Whether a word is not among those that are counted anyway: see `both_halves`.
        const auto is_new = [&](E lo, E hi) {
            return !known.contains({lo, hi}) && !alone[0].contains(lo) && !alone[1].contains(hi) &&
                   !(contains(by_pointer[0], lo) && contains(by_pointer[1], hi));
        };
        // The same for one half with whatever was there before.
        const auto mixes = [&](const std::optional<E>& lo, const std::optional<E>& hi) {
            if (lo && hi) return is_new(*lo, *hi);
            const auto& others = all[lo ? 1 : 0];
            return std::any_of(others.begin(), others.end(), [&](E x) { return lo ? is_new(*lo, x) : is_new(x, *hi); });
        };
        Words::Mixed now;
        // Between two stores another task only finds a half that counts as stored alone.
        for (size_t n = 0; tasks && !now.in_reading && n < pairs.size(); n++) {
            now.in_reading = mixes(pairs[n].first, std::nullopt) || mixes(std::nullopt, pairs[n].second);
        }
        for (const Half& x : mine) {
            const uint8_t who = x.visible ? uint8_t{0} : x.after & reading;
            if ((who & ~now.seen_by) != 0 && mixes(x.low, x.high)) now.seen_by |= who;
        }
        // The handler that stores such a word before the second half comes, or whoever sees it.
        const auto comes_between = [&](const Half& x) {
            now.stays = now.stays || x.visible;
            if (!x.visible) now.seen_by |= x.after & reading;
        };
        uint8_t listed = 0;
        FxSet<std::pair<E, E>> torn;
        const auto* stored = out.by_handlers.get(k);
        for (size_t n = 0; stored && n < stored->size(); n++) {
            const Words::Stored& x = (*stored)[n];
            listed |= x.who;
            // What is stored alone has been put together with everything.
            if ((x.who & storing) == 0 || !x.low || !x.high) continue;
            now.in_reading = now.in_reading || mixes(x.low, std::nullopt) || mixes(std::nullopt, x.high);
            for (const Half& y : mine) {
                if ((y.before & x.who & storing) == 0) continue;
                const std::pair w{y.low_is_new ? *y.low : *x.low, y.low_is_new ? *x.high : *y.high};
                if (is_new(w.first, w.second)) comes_between(y);
                if (y.visible && torn.insert(w)) out.torn[k].push_back(w);
            }
        }
        // Stores through pointers are not listed.
        if ((storing & ~listed) != 0) {
            now.in_reading = now.unlisted = true;
            for (const Half& y : mine) {
                if ((y.before & storing & ~listed) != 0) comes_between(y);
            }
        }
        if (now == Words::Mixed{}) continue;
        Words::Mixed& known_so_far = out.mixed[leads.banks.any(k)];
        known_so_far.seen_by |= now.seen_by;
        known_so_far.stays |= now.stays;
        known_so_far.in_reading |= now.in_reading;
        known_so_far.unlisted |= now.unlisted;
    }
}

Words::Mixed Analyzer::how_mixed(const Words& words, Key k) const {
    const Words::Mixed* known = words.mixed.get(leads.banks.any(k));
    if (known || words.together.contains(leads.banks.any(k))) return known ? *known : Words::Mixed{};
    // It is only stored through pointers. For what comes between two stores see `Values`.
    Words::Mixed out;
    out.in_reading = stored_by(k) != 0 || in_a_task(k);
    return out;
}

bool Analyzer::can_be_mixed(const Words& words, const Node& low, const Node& high) const {
    const Words::Mixed now = how_mixed(words, low.b);
    if (now.stays) return true;
    for (const Node& n : {low, high}) {
        const FuncId func = n.op == Op::In    ? n.a
                            : n.op == Op::Phi ? sc[n.a].func
                            : n.op == Op::Out ? sites[n.a].func
                                              : NOBODY;
        const uint8_t* who = words.run_by.get(func);
        if (who && (*who & now.seen_by) != 0) return true;
    }
    return now.in_reading && read_apart(words, low, high);
}

bool Analyzer::read_apart(const Words& words, const Node& low, const Node& high) const {
    if (low.op != Op::Vol && high.op != Op::Vol) return false;
    if (low.op != high.op) return true;
    if (low.c == high.c || (ar.only_pointers(low.c) && ar.only_pointers(high.c) && !in_a_task(low.b))) return false;
    const auto* whole = words.whole.get(low.b);
    const std::pair when{ar.in_frame(low.c, 0), ar.in_frame(high.c, 0)};
    return !whole || !contains(*whole, when);
}

uint64_t Words::version(Key k) const {
    if (const uint64_t* known = versions.get(k)) return *known;
    Fx fx;
    const auto add = [&](const auto* list, const auto& each) {
        fx.add(list ? list->size() : 0);
        if (!list) return;
        for (const auto& x : *list) each(x);
    };
    add(together.get(k), [&](const auto& x) { hash_into(fx, x); });
    add(without_next.get(k), [&](E e) { fx.add(e); });
    add(without_previous.get(k + 1), [&](E e) { fx.add(e); });
    for (const auto* maps : {&by_pointer, &either}) {
        for (const auto& map : *maps) add(map.get(k), [&](E e) { fx.add(e); });
    }
    add(by_handlers.get(k), [&](const Stored& x) {
        fx.add(x.low.value_or(UINT32_MAX));
        fx.add(x.high.value_or(UINT32_MAX));
        fx.add(x.who | x.surely << 8);
    });
    add(whole.get(k), [&](const auto& x) { hash_into(fx, x); });
    add(torn.get(k), [&](const auto& x) { hash_into(fx, x); });
    if (const Mixed* m = mixed.get(k)) fx.add(m->seen_by | (m->stays ? 0x100u : 0u) | (m->in_reading ? 0x200u : 0u) | (m->unlisted ? 0x400u : 0u));
    return versions[k] = fx.finish();
}

/// How many values a cell can get from anywhere.
size_t Analyzer::uses_of(Key k, const Stores& all) const {
    size_t n = 0;
    for (const Key x : is_mem(k) ? leads.banks.alike(k) : std::vector<Key>{k}) {
        for (const auto* m : {&all, &std::as_const(vol), &std::as_const(loose), &std::as_const(in_tasks)}) {
            if (const auto* v = m->get(x)) n += v->size();
        }
    }
    for (const auto& [_, again] : reentries) n += k < NREG ? again.from.size() : 0;
    return n;
}

void Analyzer::used_cell(Key k, const Stores& all) {
    deps.cells.insert(k, uses_of(k, all));
    saw_restless = saw_restless || is_restless(k);
}

/// Replace each symbol by `replace(symbol, node)`, or move it to the frame `frame(node)`.
template <class F, class G>
Analyzer::Alternative Analyzer::rebuild(const Alternative& from, const F& replace, const G& frame) {
    FxMap<E, E> memo;
    Alternative out = from;
    for (E& e : out.trees()) e = ar.reframe(e, memo, replace, frame);
    for (auto& c : out.conds) c.first = ar.reframe(c.first, memo, replace, frame);
    return out;
}

/// Give the frames of an alternative numbers in the order they come up, so that two that
/// are the same get the same names. `conds` are those of its conditions that matter.
void Analyzer::number_frames(Alternative& alt, Conds& conds) {
    if (alt.frames.size() == 1) return;
    std::vector<uint32_t> order;
    std::vector<E> todo(alt.trees().rbegin(), alt.trees().rend());
    FxSet<E> seen;
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        if (!seen.insert(e)) continue;
        const Node n = ar.node(e);
        if (is_symbol(n.op) && n.op != Op::Init && n.op != Op::Long) {
            const uint32_t at = ar.frame_of(n);
            if (!contains(order, at)) order.push_back(at);
        }
        const int count = n.op == Op::Vol ? 1 : arity(n.op);
        if (count >= 3 || n.op == Op::Long) todo.push_back(n.c);
        if (count >= 2) todo.push_back(n.b);
        if (count >= 1) todo.push_back(n.a);
    }
    // Where a routine was called from is needed even if nothing else is.
    for (size_t i = 0; i < order.size(); i++) {
        const uint32_t outer = alt.frames[order[i]].outer;
        if (outer != NOBODY && !contains(order, outer)) order.push_back(outer);
    }
    std::vector<Alternative::Frame> used;
    std::vector<uint32_t> now(alt.frames.size(), 0);
    bool same = true;
    for (const uint32_t x : order) {
        same = same && x == used.size();
        now[x] = static_cast<uint32_t>(used.size());
        used.push_back(alt.frames[x]);
    }
    if (used.empty()) used.emplace_back();
    for (auto& x : used) {
        if (x.outer != NOBODY) x.outer = now[x.outer];
    }
    alt.frames = std::move(used);
    if (same) return;
    FxMap<E, E> memo;
    const auto stays = [](E, const Node&) -> std::optional<E> { return std::nullopt; };
    const auto renumber = [&](const Node& n) { return now[ar.frame_of(n)]; };
    for (E& e : alt.trees()) e = ar.reframe(e, memo, stays, renumber);
    for (auto& c : conds) c.first = ar.reframe(c.first, memo, stays, renumber);
}

/// Which scopes every way to a scope leads through.
const Analyzer::Shape& Analyzer::shape_of(FuncId id) {
    Shape& x = shapes[id];
    if (x.walks == walks && !x.before.empty()) return x;
    x = {walks, {}};
    const ScopeId entry = f[id].first();
    // Scopes in an order in which each comes after the one before it on some way there.
    std::vector<ScopeId> done;
    FxSet<ScopeId> seen;
    seen.insert(entry);
    std::vector<std::pair<ScopeId, size_t>> stack{{entry, 0}};
    const auto counts = [&](const Edge& e) { return sc[e.to].dead || !e.dead; };
    while (!stack.empty()) {
        auto& [s, i] = stack.back();
        if (i == sc[s].succ.size()) {
            done.push_back(s);
            stack.pop_back();
            continue;
        }
        const Edge& e = sc[s].succ[i++];
        if (counts(e) && seen.insert(e.to)) stack.emplace_back(e.to, 0);
    }
    std::reverse(done.begin(), done.end());
    FxMap<ScopeId, uint32_t> number;
    for (uint32_t n = 0; n < done.size(); n++) number.insert(done[n], n);
    std::vector<uint32_t> before(done.size(), UINT32_MAX);
    before[0] = 0;
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t n = 1; n < done.size(); n++) {
            uint32_t best = UINT32_MAX;
            for (const ScopeId p : sc[done[n]].parents) {
                const uint32_t* from = number.get(p);
                const auto& to = sc[p].succ;
                const bool usable =
                    from && before[*from] != UINT32_MAX &&
                    std::any_of(to.begin(), to.end(), [&](const Edge& e) { return e.to == done[n] && counts(e); });
                if (!usable) continue;
                uint32_t a = *from, b = best == UINT32_MAX ? *from : best;
                while (a != b) {
                    if (a > b) a = before[a];
                    else b = before[b];
                }
                best = a;
            }
            if (before[n] != best) before[n] = best, changed = true;
        }
    }
    for (uint32_t n = 0; n < done.size(); n++) x.before.insert(done[n], n == 0 ? NOBODY : done[before[n]]);
    return x;
}

/// Whether every way to scope `s` leads through another scope, `first`.
bool Analyzer::comes_first(ScopeId first, ScopeId s) {
    if (first == s || sc[first].func != sc[s].func) return false;
    const Shape& x = shape_of(sc[s].func);
    for (const ScopeId* at = x.before.get(s); at && *at != NOBODY; at = x.before.get(*at)) {
        if (*at == first) return true;
    }
    return false;
}

/// Whether a symbol, seen from some place after scope `s`, got its value before control came
/// to `s` the last time. Then it is still the same one on the way there.
bool Analyzer::is_older(const Node& n, ScopeId s) {
    const FuncId func = sc[s].func;
    switch (n.op) {
        case Op::In: return n.a == func;
        case Op::Phi: return comes_first(n.a, s);
        case Op::Out: return comes_first(sites[n.a].scope, s);
        case Op::Hw: case Op::Load: case Op::Vol: {
            const uint32_t when = n.op == Op::Hw ? n.b : n.c;
            const Loc at = ar.at_of(when);
            const auto copy = ar.copy_of(when);
            const ScopeId* by = at != SOMEWHERE && copy ? f[func].owner.get({*copy, at}) : nullptr;
            return by && comes_first(*by, s);
        }
        default: return false;
    }
}

/// What the RAM cell at `addr` holds when a certain read through a pointer happens: one
/// tree for each scope with that instruction, out of those in routine `func` if it is one
/// of them.
std::vector<E> Analyzer::seen_at(uint32_t when, uint16_t addr, FuncId func) {
    std::vector<E> out, elsewhere;
    const auto* all = memory_at.get(when);
    if (!all) all = memory_at.get(ar.at_of(when));
    if (!all) return out;
    for (const Seen& x : *all) {
        if (!sc[x.scope].entry) continue;
        deps.scopes.insert(x.scope);
        State st;
        st.mem = x.mem;
        st.blurred = x.blurred;
        (sc[x.scope].func == func ? out : elsewhere).push_back(value(sc[x.scope].func, st, plain_cell(addr)));
    }
    // The same code can be part of several routines.
    if (out.empty()) out = std::move(elsewhere);
    sort_unique(out);
    return out;
}

/// The symbol for the cell next to that of `sym`, if the program stores a number
/// to both together and both are needed.
std::optional<E> Analyzer::other_half(const Alternative& from, E sym) const {
    const Node n = ar.node(sym);
    if (!is_mem(n.b) || is_sym(n.b) || leads.banks.selected(n.b) || in_banks.contains(leads.banks.any(n.b)))
        return std::nullopt;
    std::optional<E> found;
    for (const E s : ar.symbols(from.trees())) {
        const Node m = ar.node(s);
        if (m.op != n.op || (n.op != Op::Vol && m.a != n.a) || !is_mem(m.b) || is_sym(m.b)) continue;
        if (ar.frame_of(m) != ar.frame_of(n)) continue;
        const bool above = m.b == n.b + 1 && neighbors.together.contains(n.b);
        const bool below = m.b + 1 == n.b && neighbors.together.contains(m.b);
        if (!above && !below) continue;
        // Three in a row: there is no telling which two belong together.
        if (found && ar.node(*found).b != m.b) return std::nullopt;
        found = s;
    }
    return found;
}

/// The values that two neighboring cells can have at the same time, if they are
/// known to hold one number. Nothing if there are too many. What was stored at some other
/// time is in the frame `then`, or in that and the next one if it was at different times.
std::optional<std::vector<std::pair<E, E>>> Analyzer::both_halves(E sym, E other, const Stores& all, uint32_t then) {
    const Node n = ar.node(sym), m = ar.node(other);
    const bool is_low = n.b < m.b;
    const Node low = is_low ? n : m, high = is_low ? m : n;
    used_cell(low.b, all);
    used_cell(high.b, all);
    const auto of = [&](const auto& map, Key k) { return in_any_bank(map, k); };
    std::vector<std::pair<E, E>> out;
    const auto add = [&](E lo, E hi) {
        const auto x = is_low ? std::pair(lo, hi) : std::pair(hi, lo);
        if (!contains(out, x)) out.push_back(x);
    };
    const auto together = [&](E lo, E hi) {
        const E first = ar.in_frame_only(ar.eval(lo), then);
        const E second = ar.in_frame_only(ar.eval(hi), then);
        add(first, second);
    };
    const auto apart = [&](E lo, E hi) {
        const E first = ar.in_frame_only(ar.eval(lo), then);
        const E second = ar.in_frame_only(ar.eval(hi), then + 1);
        add(first, second);
    };
    // What gets into one half alone.
    std::vector<E> lows = of(neighbors.without_next, low.b), highs = of(neighbors.without_previous, high.b);
    std::vector<E> any_low = of(all, low.b), any_high = of(all, high.b);
    // Loops that clear or copy memory through a pointer do all of it.
    auto moved_low = of(stored_by_pointer(low.b), low.b), moved_high = of(stored_by_pointer(high.b), high.b);
    // What they did is known byte by byte then, unless there were too many words to remember.
    if (only_numbers(low.b) && only_numbers(high.b) && of(run_words, low.b).size() < MAX_RUN_WORDS) {
        moved_low.clear();
        moved_high.clear();
    }
    if (moved_low.size() * moved_high.size() > MAX_PAIRS) return std::nullopt;
    for (const E lo : moved_low) {
        for (const E hi : moved_high) apart(lo, hi);
    }
    for (const Key k : leads.banks.alike(low.b)) deps.words.insert(k, neighbors.version(k));
    const bool shared = n.op == Op::Vol;
    // Another task can have run since, and may have stored anything, as in `also_stored`.
    const bool tasks = shared && in_a_task(low.b);
    const bool interrupts = shared && (!ar.only_pointers(low.c) || !ar.only_pointers(high.c));
    std::vector<Words::Stored> by_guess;
    if (shared) {
        // What this routine knows, unless an interrupt got there first.
        add(low.a, high.a);
        lows.clear(), highs.clear(), any_low.clear(), any_high.clear();
        const auto left = [&](const std::optional<E>& lo, const std::optional<E>& hi) {
            if (lo) any_low.push_back(*lo);
            if (hi) any_high.push_back(*hi);
            if (lo && hi) together(*lo, *hi);
            else if (lo) lows.push_back(*lo);
            else if (hi) highs.push_back(*hi);
        };
        for (const Func& x : f) {
            if (!interrupts || x.kind.tag != Kind::Interrupt || !x.summary) continue;
            // Where ways through the handler meet, the cell has a symbol of its own there.
            bool met = false;
            const auto at_end = [&](Key k) -> std::optional<E> {
                const auto c = x.summary->mem.get(k);
                if (!c) return std::nullopt;
                const E v = ar.eval(tree_of(ar, k, *c));
                const Node s = ar.node(v);
                met = met || ((s.op == Op::Phi || s.op == Op::Out) && s.b == k);
                return v;
            };
            const auto lo = at_end(low.b), hi = at_end(high.b);
            if (!met) {
                left(lo, hi);
                continue;
            }
            // Then take what the handler stores on these ways. If it stores nothing on one of
            // them, that adds nothing. See `solve_target`.
            saw_ways = true;
            if (!follow_ways) continue;
            for (const auto& w : of(neighbors.by_handlers, low.b)) {
                if ((w.surely >> x.kind.n & 1) != 0) left(w.low, w.high);
                else if ((w.who >> x.kind.n & 1) != 0) by_guess.push_back(w);
            }
        }
        if (tasks) {
            const auto more = [](std::vector<E>& to, const std::vector<E>& from) { to.insert(to.end(), from.begin(), from.end()); };
            more(lows, of(neighbors.without_next, low.b));
            more(highs, of(neighbors.without_previous, high.b));
            more(any_low, of(all, low.b));
            more(any_high, of(all, high.b));
        }
        sort_unique(any_low);
        sort_unique(any_high);
    }
    if (!shared || tasks) {
        for (const auto& [lo, hi] : of(neighbors.together, low.b)) together(lo, hi);
        // Loops that were executed store numbers.
        for (const uint8_t v : of(run_writes, low.b)) {
            if (contains(of(run_writes, high.b), v)) add(ar.k(v), ar.k(v));
        }
    }
    // Of these, only what `aimed` lists counts for code in RAM.
    const auto by_pointers = [&](const auto& map, Key half) {
        std::vector<E> list = of(map, low.b);
        if (is_the_code(half)) std::erase_if(list, [&, known = of(aimed, half)](E e) { return !contains(known, e); });
        return list;
    };
    for (const E e : by_pointers(neighbors.by_pointer[0], low.b)) lows.push_back(e);
    for (const E e : by_pointers(neighbors.by_pointer[1], high.b)) highs.push_back(e);
    sort_unique(lows);
    sort_unique(highs);
    // If anything else stores one half alone, the other one can still be from a handler.
    const std::vector<E> lone_lows = shared && !tasks ? of(neighbors.without_next, low.b) : std::vector<E>{};
    const std::vector<E> lone_highs = shared && !tasks ? of(neighbors.without_previous, high.b) : std::vector<E>{};
    // The other half can be from a pointer as well.
    const auto also = [](std::vector<E> list, const std::vector<E>& more) {
        list.insert(list.end(), more.begin(), more.end());
        sort_unique(list);
        return list;
    };
    const std::vector<E> other_lows = also(any_low, moved_low), other_highs = also(any_high, moved_high);
    if (out.size() + lows.size() * (other_highs.size() + 1) + highs.size() * (other_lows.size() + 1) +
            lone_lows.size() * other_highs.size() + lone_highs.size() * other_lows.size() > MAX_PAIRS)
        return std::nullopt;
    for (const E lo : lone_lows) {
        for (const E hi : other_highs) apart(lo, hi);
    }
    for (const E hi : lone_highs) {
        for (const E lo : other_lows) apart(lo, hi);
    }
    for (const E lo : lows) {
        for (const E hi : other_highs) apart(lo, hi);
        if (shared) add(ar.in_frame_only(lo, then), high.a);
    }
    for (const E hi : highs) {
        for (const E lo : other_lows) apart(lo, hi);
        if (shared) add(low.a, ar.in_frame_only(hi, then));
    }
    FxSet<std::pair<E, E>> known;
    const auto is_new = [&](E lo, E hi) {
        if (known.empty()) known.insert_all(out);
        const E later = ar.in_frame_only(hi, then + 1);
        return !known.contains(is_low ? std::pair(lo, hi) : std::pair(hi, lo)) &&
               !known.contains(is_low ? std::pair(lo, later) : std::pair(later, lo));
    };
    // A pointer that can hit either half changes one of them. What that makes is left out: often
    // the pointer reaches much less than is known, and nearly nothing of it would be true.
    const auto framed = [&](E v) { return ar.in_frame_only(ar.eval(v), then); };
    const auto one_changes = [&](std::vector<E> from, bool is_lo) {
        if (from.empty() || (half_changed & BY_POINTER) != 0) return;
        for (E& v : from) v = framed(v);
        std::vector<E> others = of(all, is_lo ? high.b : low.b);
        for (E& v : others) v = framed(v);
        if (shared) others.push_back(is_lo ? high.a : low.a);
        for (const E v : from) {
            for (const E x : others) {
                if (is_lo ? is_new(v, x) : is_new(x, v)) {
                    half_changed |= BY_POINTER;
                    return;
                }
            }
        }
    };
    one_changes(by_pointers(neighbors.either[0], low.b), true);
    one_changes(by_pointers(neighbors.either[1], high.b), false);
    if (!shared) {
        if (can_be_mixed(neighbors, low, high)) half_changed |= BY_INTERRUPT;
        return out;
    }
    for (const auto& w : by_guess) {
        if (!w.low || !w.high || is_new(framed(*w.low), framed(*w.high))) half_changed |= BY_GUESS;
    }
    if ((!interrupts && !tasks) || (half_changed & BY_INTERRUPT) != 0) return out;
    // The halves of a word that an interrupt or task came between, unless that is among these anyway.
    const bool apart_in_time = read_apart(neighbors, low, high);
    const Words::Mixed how = how_mixed(neighbors, low.b);
    bool mixed = how.unlisted && (how.stays || apart_in_time);
    for (const auto& [lo, hi] : of(neighbors.torn, low.b)) {
        mixed = mixed || is_new(framed(lo), framed(hi));
    }
    if (apart_in_time) {
        for (auto* list : {&any_low, &any_high}) {
            for (E& v : *list) v = framed(v);
        }
        for (const E lo : any_low) mixed = mixed || is_new(lo, high.a);
        for (const E hi : any_high) mixed = mixed || is_new(low.a, hi);
        for (const E lo : any_low) {
            for (const E hi : any_high) mixed = mixed || is_new(lo, hi);
        }
    }
    if (mixed) half_changed |= BY_INTERRUPT;
    return out;
}

/// Whether all that is ever stored in a cell is known as numbers, for code in RAM.
bool Analyzer::only_numbers(Key k) const {
    if (!is_the_code(k)) return false;
    const RamByte* known = stored_in(static_cast<uint16_t>(k));
    return known && !known->more;
}

/// All alternatives for one symbol, or nothing if it is a true unknown.
/// The inputs of a routine that was entered through a known call are what that call hands
/// over. Conditions on them are then about the same symbols as everything else.
void Analyzer::fill_inputs(Alternative& alt) {
    const auto known_call = [](const Alternative::Frame& x) { return x.site != NOBODY && x.outer != NOBODY; };
    if (std::none_of(alt.frames.begin(), alt.frames.end(), known_call)) return;
    FxMap<std::pair<uint32_t, Key>, E> done;
    const auto same = [&](const Node& x) { return ar.frame_of(x); };
    const auto input = [&](const auto& self, const Node& x) -> std::optional<E> {
        if (x.op != Op::In || x.b == KEY_RET) return std::nullopt;
        const uint32_t at = ar.frame_of(x);
        const Alternative::Frame& home = alt.frames[at];
        if (!known_call(home) || home.func != x.a) return std::nullopt;
        if (const E* e = done.get({at, x.b})) return *e;
        const Site& site = sites[home.site];
        deps.funcs.insert(x.a);
        deps.scopes.insert(site.scope);
        // The caller can have been entered through a known call as well.
        FxMap<E, E> memo;
        const E given = ar.reframe(
            ar.in_frame_only(ar.eval(handed_over(site, x.b)), home.outer), memo,
            [&](E, const Node& y) { return self(self, y); }, same);
        done.insert({at, x.b}, given);
        return given;
    };
    alt = rebuild(alt, [&](E, const Node& x) { return input(input, x); }, same);
}

/// What the first tree is made of that the loop at `loop` makes from itself in every round: a pointer
/// that it moves. An index that something is read with does not count, because what is read says
/// nothing about the rounds.
std::vector<E> Analyzer::counted_by(const Alternative& alt, ScopeId loop, uint32_t frame) {
    const Scope& s = sc[loop];
    std::vector<E> out;
    for (const E e : ar.outer_symbols(alt.slots[0])) {
        const Node x = ar.node(e);
        if (x.op != Op::Phi || x.a != loop || ar.frame_of(x) != frame) continue;
        const E own = ar.in_frame_only(e, 0);
        for (const Edge* from : arrivals(loop)) {
            const E v = ar.eval(from->state.get(ar, origin(s.func), opt.cgb, leads, x.b));
            if (v == own || !contains(ar.symbols(v), own)) continue;
            out.push_back(own);
            break;
        }
    }
    return out;
}

/// Whether a loop only ends by a test of what it has `counted`, or of a byte there. Then each value that
/// passes the test is one that the loop can end with.
bool Analyzer::tests_itself(ScopeId loop, const std::vector<E>& counted) const {
    const auto& body = sc[loop].loop->body;
    const auto known = [&](E s) { return contains(counted, s); };
    const auto about_it = [&](E c) {
        const auto needs = ar.outer_symbols(c);
        return std::all_of(needs.begin(), needs.end(), [&](E s) {
            if (known(s)) return true;
            if (ar.node(s).op != Op::Load) return false;
            const auto from = ar.symbols(ar.node(s).a);
            return !from.empty() && std::all_of(from.begin(), from.end(), known);
        });
    };
    std::set<std::pair<E, bool>> stays;
    for (const ScopeId s : body) {
        for (const Edge& e : sc[s].succ) {
            if (!e.dead && body.contains(e.to)) stays.insert(e.conds.begin(), e.conds.end());
        }
    }
    for (const ScopeId s : body) {
        for (const Edge& e : sc[s].succ) {
            if (e.dead || body.contains(e.to)) continue;
            // What decides is the test that goes the other way where the loop goes on.
            const bool decides = std::any_of(e.conds.begin(), e.conds.end(), [&](const auto& c) {
                return stays.contains({c.first, !c.second}) && about_it(c.first);
            });
            if (!decides) return false;
        }
    }
    return true;
}

std::optional<std::vector<Analyzer::Alternative>> Analyzer::expand(const Alternative& from, E sym, const Stores& all) {
    const Node n = ar.node(sym);
    const uint32_t mine = ar.frame_of(n), fresh = static_cast<uint32_t>(from.frames.size());
    const Alternative::Frame home = from.frames[mine];
    std::vector<Alternative> out;
    // A pointer that turns out to hit a cell only later changes what `State::get` says of it.
    const auto depends_on = [&](Key k) {
        if (is_mem(k)) used_cell(k, all);
    };
    // Everything that was `op` of `n.a` becomes what the state at the end of an edge or call
    // makes of it. That is one step back in time: only what is older, going by `older`, was
    // the same then. `extra` holds there, too.
    const auto arrive_from = [&](Op op, FuncId func, const State& st, const Conds& extra, const auto& older, FuncId callee, ScopeId at) {
        const uint32_t later = fresh, inside = fresh + 1;
        const Origin place = origin(func);
        FxMap<E, E> memo;
        const auto stays = [](E, const Node&) -> std::optional<E> { return std::nullopt; };
        const auto then = [&](const Node& x) { return ar.frame_of(x) == CALLEE ? inside : mine; };
        Alternative alt = rebuild(
            from,
            [&](E, const Node& x) -> std::optional<E> {
                if (x.op != op || x.a != n.a || x.b == KEY_RET || ar.frame_of(x) != mine) return std::nullopt;
                depends_on(x.b);
                return ar.reframe(ar.eval(st.get(ar, place, opt.cgb, leads, x.b)), memo, stays, then);
            },
            [&](const Node& x) {
                const uint32_t at = ar.frame_of(x);
                return at == mine && !older(x) ? later : at;
            });
        for (const auto& [c, want] : extra) {
            const E moved = ar.reframe(c, memo, stays, then);
            alt.conds.emplace_back(moved, want);
        }
        alt.moves(mine);
        alt.frames[mine].func = func;
        alt.frames[mine].at = at;
        alt.frames.push_back(home);
        if (callee == NOBODY) alt.frames.push_back({callee, home.depth + 1, NOBODY, mine});
        else alt.frames.push_back({callee, home.depth + 1, n.a, mine, f[callee].exit});
        out.push_back(std::move(alt));
    };
    const auto none = [](const Node&) { return false; };
    // Something that was stored there at any time.
    const auto becomes = [&](E v, uint32_t frame) {
        const E by = ar.in_frame_only(ar.eval(v), frame);
        Alternative alt = rebuild(
            from, [&](E e, const Node&) { return e == sym ? std::optional(by) : std::nullopt; },
            [&](const Node& x) { return ar.frame_of(x); });
        if (frame == fresh) alt.frames.push_back({NOBODY, home.depth});
        out.push_back(std::move(alt));
    };
    // What the symbol itself hides, seen from the same point in time.
    const auto is = [&](E v) {
        out.push_back(rebuild(
            from, [&](E e, const Node&) { return e == sym ? std::optional(v) : std::nullopt; },
            [&](const Node& x) { return ar.frame_of(x); }));
    };
    const auto any_of = [&](const std::vector<E>& vals) {
        if (vals.empty() || vals.size() > MAX_STORED) return false;
        for (const E v : vals) becomes(v, fresh);
        return true;
    };
    const auto stored = [&](Key k) {
        std::vector<E> vals;
        for (const Key x : leads.banks.alike(k)) {
            if (const auto* more = all.get(x)) vals.insert(vals.end(), more->begin(), more->end());
            const auto others = by_pointer_in(x);
            vals.insert(vals.end(), others.begin(), others.end());
            saw_pointer = saw_pointer || (!only_numbers(x) && stored_by_pointer(x).contains(x));
            std::erase_if(vals, [&](E e) { return !counts_in(x, e); });
        }
        sort_unique(vals);
        return vals;
    };
    // Two cells with one number change together.
    const bool anything = n.op == Op::Vol || (n.op == Op::In && f[n.a].kind.tag != Kind::Routine && is_mem(n.b));
    if (const auto other = anything ? other_half(from, sym) : std::nullopt) {
        auto pairs = both_halves(sym, *other, all, fresh);
        if (pairs && (is_the_code(n.b) || is_the_code(ar.node(*other).b))) {
            // As in `stored`.
            const Key first = n.b, second = ar.node(*other).b;
            const auto counts = [&](const auto& x) { return counts_in(first, x.first) && counts_in(second, x.second); };
            if (std::any_of(pairs->begin(), pairs->end(), counts)) std::erase_if(*pairs, [&](const auto& x) { return !counts(x); });
        }
        if (pairs) {
            for (const auto& [this_one, that_one] : *pairs) {
                Alternative alt = rebuild(
                    from,
                    [&, a = this_one, b = that_one](E e, const Node&) -> std::optional<E> {
                        return e == sym ? std::optional(a) : e == *other ? std::optional(b) : std::nullopt;
                    },
                    [&](const Node& x) { return ar.frame_of(x); });
                alt.frames.push_back({NOBODY, home.depth});
                alt.frames.push_back({NOBODY, home.depth});
                out.push_back(std::move(alt));
            }
            if (out.empty()) return std::nullopt;
            return out;
        }
    }
    switch (n.op) {
        case Op::Phi: {
            const Scope& s = sc[n.a];
            deps.scopes.insert(n.a);
            deps.scopes.insert_all(s.parents);
            const auto older = [&](const Node& x) { return is_older(x, n.a); };
            const bool left = home.at != NOBODY && s.loop && !s.loop->body.contains(home.at);
            const std::vector<E> counted = left ? counted_by(from, n.a, mine) : std::vector<E>{};
            saw_counter = saw_counter || (!counted.empty() && !tests_itself(n.a, counted));
            for (const ScopeId p : s.parents) {
                for (const Edge& e : sc[p].succ) {
                    if (e.to == n.a && (s.dead || !e.dead)) arrive_from(Op::Phi, s.func, e.state, e.conds, older, NOBODY, p);
                }
            }
            if (at_entry(s)) arrive_from(Op::Phi, s.func, f[s.func].init, {}, older, NOBODY, NOBODY);
            for (Alternative& alt : out) alt.some_round = alt.some_round || !counted.empty();
            break;
        }
        case Op::Out: {
            if (is_sym(n.b)) return std::nullopt;
            const Site& site = sites[n.a];
            deps.scopes.insert(site.scope);
            deps.funcs.insert_all(site.callees);
            // Whatever is left of this routine is from before the call, or else from after
            // it, and then nothing that comes from before the call has the same name.
            const auto same = [](const Node&) { return true; };
            for (const FuncId g : site.callees) {
                if (const auto st = outcome(n.a, g, Results::Apart))
                    arrive_from(Op::Out, site.func, *st, site.conds, same, g, site.scope);
            }
            break;
        }
        case Op::In: {
            if (n.b == KEY_RET) return std::nullopt;
            deps.funcs.insert(n.a);
            const Func& func = f[n.a];
            if (home.site != NOBODY && home.func == n.a) {
                // The solver came here from the end of this call, so it started there, too.
                // But the frame of the caller has moved on since.
                const Site& site = sites[home.site];
                deps.scopes.insert(site.scope);
                Alternative alt = rebuild(
                    from,
                    [&](E, const Node& y) -> std::optional<E> {
                        if (y.op != Op::In || y.a != n.a || y.b == KEY_RET || ar.frame_of(y) != mine) return std::nullopt;
                        depends_on(y.b);
                        if (handler_came_before(site, y.b)) half_changed |= BEFORE_CALL;
                        return ar.in_frame_only(ar.eval(handed_over(site, y.b)), fresh);
                    },
                    [&](const Node& y) { return ar.frame_of(y); });
                alt.frames.push_back({site.func, home.depth - 1, NOBODY, NOBODY, site.scope});
                out.push_back(std::move(alt));
            } else if (func.kind.tag == Kind::Routine) {
                for (const SiteId x : func.callers) {
                    const Site& site = sites[x];
                    deps.scopes.insert(site.scope);
                    FxMap<E, E> memo;
                    Alternative alt = rebuild(
                        from,
                        [&](E, const Node& y) -> std::optional<E> {
                            if (y.op != Op::In || y.a != n.a || y.b == KEY_RET || ar.frame_of(y) != mine)
                                return std::nullopt;
                            depends_on(y.b);
                            if (handler_came_before(site, y.b)) half_changed |= BEFORE_CALL;
                            return ar.in_frame_only(ar.eval(handed_over(site, y.b)), mine);
                        },
                        [&](const Node& y) {
                            const uint32_t at = ar.frame_of(y);
                            return at == mine ? fresh : at;
                        });
                    for (const auto& [c, want] : site.conds) alt.conds.emplace_back(ar.in_frame_only(c, mine), want);
                    alt.moves(mine);
                    alt.frames.push_back(home);
                    alt.frames[mine] = {site.func, home.depth == 0 ? 0 : home.depth - 1, NOBODY, NOBODY, site.scope};
                    out.push_back(std::move(alt));
                }
            } else if (is_mem(n.b)) {
                // Entered from anywhere: a cell can hold anything ever stored
                // there.
                used_cell(n.b, all);
                if (!any_of(stored(n.b))) return std::nullopt;
            } else {
                if (func.kind.tag != Kind::Interrupt) return std::nullopt;
                for (const auto& [id, r] : waiting()) arrive_from(Op::In, id, State{r, {}}, {}, none, NOBODY, NOBODY);
                assumed = true;
                if (out.empty()) return std::nullopt;
            }
            break;
        }
        case Op::Vol: {
            used_cell(n.b, all);
            if (left_by_open_call(n)) half_changed |= AFTER_CALL;
            if (n.b < NREG) {
                for (const JumpId id : switches_at(ar.at_of(n.c))) deps.scopes.insert(jumps[id].scope);
            }
            is(n.a);
            std::vector<E> vals;
            saw_pointer = saw_pointer || (!only_numbers(n.b) && stored_by_pointer(n.b).contains(n.b));
            for (const E v : also_stored(n.b, n.c)) vals.push_back(ar.eval(v));
            vals.erase(std::unique(vals.begin(), vals.end()), vals.end());
            for (const E v : vals) {
                if (v != n.a || !ar.as_const(v)) becomes(v, fresh);
            }
            break;
        }
        case Op::Load: {
            // Reached RAM through a pointer that is known by now.
            const auto a = ar.as_const(n.a);
            if (!a || *a < 0x8000 || !reads_back(*rom, *a, opt.cgb)) return std::nullopt;
            // A search that comes to the copy of work RAM has most likely joined two halves that never
            // belong together. What lies there is no table, so the list stays open instead.
            if (Rom::in_copy(*a)) return std::nullopt;
            const auto read = [&](E v) {
                return rom->keeps_half(*a) ? ar.eval(half_kept(ar, v, ar.sym(Op::Hw, *a, ar.in_frame(n.c, 0), 0))) : v;
            };
            // What that cell holds in the scope that reads it.
            if (in_scope) {
                const auto vals = seen_at(ar.in_frame(n.c, 0), *a, home.func);
                if (vals.size() == 1) {
                    is(ar.in_frame_only(read(vals[0]), mine));
                    break;
                }
                if (!vals.empty()) {
                    for (const E v : vals) becomes(read(v), fresh);
                    break;
                }
            }
            const Key k = plain_cell(*a);
            used_cell(k, all);
            std::vector<E> vals = stored(k);
            for (E& v : vals) v = read(v);
            if (!any_of(vals)) return std::nullopt;
            break;
        }
        case Op::Long: is(n.c); break;
        default: return std::nullopt;
    }
    return out;
}

/// Later definitions are replaced before earlier ones, those of a routine before those of
/// its caller, and inputs last.
std::array<uint64_t, 4> Analyzer::rank(const Alternative& alt, E sym) const {
    const Node n = ar.node(sym);
    const uint64_t depth = alt.frames[ar.frame_of(n)].depth;
    switch (n.op) {
        case Op::Long: return {4, 0, 0, n.a};
        case Op::Vol: return {3, depth, 0, ar.at_of(n.c)};
        case Op::Phi: return {2, depth, sc[n.a].order, 0};
        case Op::Out: return {2, depth, sc[sites[n.a].scope].order, (uint64_t{sites[n.a].loc} << 8 | sites[n.a].step) + 1};
        case Op::In: return {1, 0, 0, 0};
        default: return {0, 0, 0, 0};
    }
}

std::optional<E> Analyzer::table_read(E root) const {
    const auto read = table_load(root);
    return read ? std::optional(ar.node(*read).a) : std::nullopt;
}

/// The read that an address comes from.
std::optional<E> Analyzer::table_load(E root) const {
    std::vector<E> todo{root};
    FxSet<E> seen;
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        if (!seen.insert(e)) continue;
        const Node n = ar.node(e);
        switch (n.op) {
            case Op::Load: return e;
            case Op::Concat:
                todo.push_back(n.a);
                todo.push_back(n.b);
                break;
            case Op::Add16: case Op::Hi: case Op::Lo: case Op::Add: todo.push_back(n.a); break;
            default: break;
        }
    }
    return std::nullopt;
}

std::optional<uint16_t> Analyzer::table_base(E addr) const {
    const auto [base, off] = ar.base_offset(addr);
    const bool fine = base && ((off >= 0x100 && off < 0x8000) || likely_byte(off));
    return fine ? std::optional(off) : std::nullopt;
}

/// How far the entries of a table are apart, if one number selects them: `x * 16 + c`. 0 if that is
/// not known.
uint32_t Analyzer::table_stride(E addr) const {
    constexpr uint32_t MAX_RECORD = 0x40;
    const auto index = ar.base_offset(addr).first;
    if (!index) return 0;
    // What `Arena::scale` takes for a number of its own has to be the same everywhere.
    std::optional<E> number;
    std::vector<E> todo{*index};
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        const Node n = ar.node(e);
        switch (n.op) {
            case Op::Const: break;
            case Op::Add: case Op::Add16: case Op::Concat:
                todo.push_back(n.b);
                [[fallthrough]];
            case Op::Shl: case Op::Rlc: case Op::Lo: case Op::And: todo.push_back(n.a); break;
            default:
                if (number.value_or(e) != e) return 0;
                number = e;
        }
    }
    const uint32_t by = ar.scale(*index);
    return by <= MAX_RECORD ? by : 0;
}

/// Where a table starts if the program works out only the low byte of the slot: `x * 2 + c`
/// next to a known high byte. A carry out of that sum is a way of its own.
uint16_t Analyzer::table_in_page(E addr) const {
    const Node slot = ar.node(addr);
    if (slot.op != Op::Concat) return 0;
    const auto page = ar.as_const(slot.a);
    if (!page || ar.as_const(slot.b)) return 0;
    const Node low = ar.node(slot.b);
    const auto offset = low.op == Op::Add ? ar.as_const(low.b) : std::nullopt;
    if (ar.scale(offset ? low.a : slot.b) < 2) return 0;
    return static_cast<uint16_t>(*page << 8 | offset.value_or(0));
}

/// Find every value of `roots` together. If `table` is set, the last root is
/// replaced by the address the first one is read from, once known.
Solved Analyzer::solve(const std::vector<E>& roots, const Conds& conds, const Stores& all, bool table, ScopeId seen_from) {
    Solved out;
    Alternative first;
    std::copy(roots.begin(), roots.end(), first.slots.begin());
    first.count = roots.size();
    first.checked = assumption.has_value();
    if (assumption) first.slots[first.count] = *assumption;
    first.conds = conds;
    if (seen_from != NOBODY) first.frames[0] = {sc[seen_from].func, 0, NOBODY, NOBODY, seen_from};
    // The table an address was read from, seen with as few symbols filled in as
    // possible. It must be the same one whichever way it is reached.
    bool one_base = true, read = false;
    const auto note_table = [&](E addr) {
        const auto base = table_base(addr);
        const auto index = ar.base_offset(addr).first;
        // A slot whose address is known says nothing about the others.
        if (!index) return;
        if (base) out.bases.insert(*base);
        if (!read) {
            out.base = base;
            // Without a start, the start is still one of the symbols in the index.
            if (base) {
                out.stride = table_stride(addr);
                // A sum of several numbers can also select what is between two records.
                if (const uint32_t by = ar.scale(*index); out.stride == 0 && by <= 8) out.stride = by;
            }
        }
        one_base = one_base && out.base == base;
        read = true;
    };
    if (table) {
        if (const auto a = table_read(roots[0])) note_table(*a);
    }
    std::deque<Alternative> todo;
    todo.push_back(std::move(first));
    // Conditions each tuple was already tried under. Fewer conditions allow
    // more, so a superset adds nothing.
    struct Tried {
        Alternative::Entered calls;
        Conds conds;
        bool some_round;
    };
    FxMap<std::array<E, 4>, std::vector<Tried>> seen;
    // Rows that do not depend on how often a loop went around.
    std::set<Row> steady;
    const auto note_rounds = [&](const Alternative& alt, const Row& row) { (alt.some_round ? out.rounds : steady).insert(row); };
    size_t steps = 0, made = 0;
    const auto leave = [&](const Alternative& alt) {
        constexpr size_t MAX_REST = 200;
        if (out.rest.size() < MAX_REST) {
            Solved::Rest& rest = out.rest.emplace_back(Solved::Rest{{}, alt.conds, alt.some_round});
            std::copy(alt.asked().begin(), alt.asked().end(), rest.slots.begin());
        } else {
            out.rest_lost = true;
        }
    };
    assumed = saw_pointer = saw_restless = saw_counter = false;
    half_changed = 0;
    // If all depends on one byte, this is how many different rows there can be.
    std::optional<size_t> most;
    // What a condition is about. The ways of a search have most conditions in common.
    FxMap<E, std::vector<E>> about;
    while (!todo.empty()) {
        // What these two find only counts if nothing is left open. That can only still change if
        // all depends on one byte.
        if ((by_checks || by_masks) && !most && (out.truncated || !out.stuck.empty())) return out;
        Alternative alt = std::move(todo.front());
        todo.pop_front();
        fill_inputs(alt);
        const auto trees = alt.trees();
        const auto asked = alt.asked();
        if (table && ar.is(asked.back(), 0)) {
            if (const auto a = table_read(trees[0])) {
                asked.back() = *a;
                note_table(*a);
            }
        }
        if (alt.checked && ar.is(trees.back(), 0)) continue;
        if (table && alt.start == 0) alt.start = table_in_page(asked.back());
        if (steps == 0) most = rows_of_a_byte(asked);
        if (std::any_of(trees.begin(), trees.end(), [&](E e) { return ar.weight(e) > MAX_TREE; })) {
            out.truncated = true;
            leave(alt);
            continue;
        }
        std::vector<E> syms = ar.symbols(trees);
        bool possible = true;
        Conds kept;
        for (const auto& [e, v] : alt.conds) {
            if (const auto k = ar.as_const(e)) {
                possible = possible && (*k == 1) == v;
            } else if (ar.weight(e) <= MAX_COND) {
                const auto& needs = about.get_or(e, [&] { return ar.symbols(e); });
                if (std::all_of(needs.begin(), needs.end(), [&](E s) { return contains(syms, s); })) {
                    kept.emplace_back(e, v);
                }
            }
        }
        if (possible && alt.frames.size() > 1) {
            number_frames(alt, kept);
            syms = ar.symbols(trees);
        }
        sort_unique(kept);
        for (size_t i = 1; i < kept.size(); i++) possible = possible && kept[i - 1].first != kept[i].first;
        if (!possible) continue;
        if (syms.empty()) {
            Row row{};
            for (size_t i = 0; i < asked.size(); i++) row[i] = *ar.as_const(asked[i]);
            out.rows.emplace(row, false);
            out.read_from(alt.start, row);
            note_rounds(alt, row);
            continue;
        }
        saw_checks = saw_checks || checks_a_byte(kept);
        if (by_checks && !kept.empty()) {
            if (const auto rows = rows_of_checks(asked, kept, true)) {
                // Another way to this jump can lead to another table.
                if (table) note_table(asked.back());
                for (const Row& r : *rows) {
                    out.rows.emplace(r, false);
                    out.read_from(alt.start, r);
                    note_rounds(alt, r);
                }
                continue;
            }
        }
        auto& tried = seen[alt.slots];
        const auto entered = alt.entered();
        const bool covered = std::any_of(tried.begin(), tried.end(), [&](const auto& before) {
            return before.calls == entered && before.some_round <= alt.some_round &&
                   std::all_of(before.conds.begin(), before.conds.end(), [&](const auto& x) { return contains(kept, x); });
        });
        if (covered) continue;
        tried.push_back({entered, kept, alt.some_round});
        if (by_masks) {
            if (const auto rows = rows_of_checks(trees, kept, false, true)) {
                if (table && !rows->empty()) note_table(trees.back());
                for (const Row& r : *rows) {
                    out.rows.emplace(r, false);
                    out.read_from(alt.start, r);
                    note_rounds(alt, r);
                }
                continue;
            }
        }
        steps++;
        if (steps > max_steps || made > MAX_STORED * max_steps || out.rows.size() > 4096) {
            out.truncated = true;
            leave(alt);
            for (const Alternative& other : todo) leave(other);
            break;
        }
        alt.conds = std::move(kept);
        std::vector<E> order = syms;
        std::stable_sort(order.begin(), order.end(), [&](E a, E b) { return rank(alt, a) > rank(alt, b); });
        // A read that is older than the place where paths meet comes after it. What the paths say
        // about it, such as whether there was a carry, would mean nothing if it was gone by then.
        const auto waits_for = [&](E read, E later) {
            const Node r = ar.node(read), n = ar.node(later);
            if (r.op != Op::Vol || (n.op != Op::Phi && n.op != Op::Out)) return false;
            const uint32_t mine = ar.frame_of(r);
            if (ar.frame_of(n) == mine) return is_older(r, n.op == Op::Phi ? n.a : sites[n.a].scope);
            // What a caller had before a call is older than all that happens in it.
            uint32_t at = alt.frames[ar.frame_of(n)].outer;
            while (at != NOBODY && at != mine) at = alt.frames[at].outer;
            return at == mine;
        };
        const auto next = std::find_if(order.begin(), order.end(), [&](E a) {
            return std::none_of(order.begin(), order.end(), [&](E b) { return waits_for(a, b); });
        });
        if (next != order.end()) std::rotate(order.begin(), next, next + 1);
        bool expanded = false;
        for (const E s : order) {
            if (auto alts = expand(alt, s, all)) {
                made += alts->size();
                std::move(alts->begin(), alts->end(), std::back_inserter(todo));
                expanded = true;
                break;
            }
        }
        if (!expanded) {
            std::vector<Row> rows;
            if (!try_all(alt, syms, out, rows)) leave(alt);
            for (const Row& r : rows) note_rounds(alt, r);
        }
        // What is known to be stored there will do then.
        if (saw_pointer && numbers_will_do) break;
        if (most && out.rows.size() >= *most) {
            // Nothing that is left can add another one.
            for (auto& [_, unlimited] : out.rows) unlimited = unlimited || *most > 64;
            out.stuck.clear();
            out.rest.clear();
            out.truncated = out.rest_lost = false;
            half_changed = 0;
            break;
        }
    }
    // If the search got to its end, so did the loop.
    if (!out.truncated && out.stuck.empty()) out.rounds.clear();
    out.any_round = saw_counter;
    std::erase_if(out.rounds, [&](const Row& r) { return steady.contains(r); });
    if (!one_base) out.base.reset();
    out.assumed = assumed;
    out.half_changed = half_changed;
    out.by_pointer = saw_pointer;
    out.restless = saw_restless;
    out.halts = waiting().size();
    return out;
}

/// How many rows `trees` can make at most, if a single byte in them decides everything.
std::optional<size_t> Analyzer::rows_of_a_byte(std::span<const E> trees) const {
    for (const E s : ar.symbols(trees)) {
        if (ar.bits(s) > 8) continue;
        std::set<Row> rows;
        bool all = true;
        for (unsigned v = 0; v < 1u << ar.bits(s) && all; v++) {
            const Pin env[] = {{s, static_cast<uint16_t>(v)}};
            Row row{};
            for (size_t i = 0; i < trees.size() && all; i++) {
                const auto x = ar.eval_env(trees[i], env);
                all = x.has_value();
                row[i] = x.value_or(0);
            }
            rows.insert(row);
        }
        if (all) return rows.size();
    }
    return std::nullopt;
}

/// Out of all values of an unknown, those that make a difference to `trees`: one for each
/// way in which the parts that depend on nothing else can turn out. Of `x & 1` there are two.
std::vector<uint16_t> Analyzer::telling_values(E sym, const std::vector<E>& trees) const {
    // The largest parts that have no other unknown in them.
    std::vector<E> parts, todo = trees;
    FxSet<E> seen;
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        if (!seen.insert(e)) continue;
        const auto needs = ar.symbols(e);
        if (!contains(needs, sym)) continue;
        const bool alone =
            std::all_of(needs.begin(), needs.end(), [&](E s) { return s == sym || ar.node(s).op == Op::Load; });
        const Node n = ar.node(e);
        const int count = arity(n.op);
        if (alone || count == 0) {
            parts.push_back(e);
            continue;
        }
        if (count >= 1) todo.push_back(n.a);
        if (count >= 2) todo.push_back(n.b);
        if (count >= 3) todo.push_back(n.c);
    }
    std::vector<uint16_t> out;
    std::set<std::vector<std::optional<uint16_t>>> outcomes_seen;
    for (unsigned v = 0; v < 1u << ar.bits(sym); v++) {
        FxMap<E, std::optional<uint16_t>> memo;
        std::vector<std::optional<uint16_t>> now;
        for (const E e : parts) now.push_back(ar.eval_with(e, sym, static_cast<uint16_t>(v), memo));
        if (outcomes_seen.insert(std::move(now)).second) out.push_back(static_cast<uint16_t>(v));
    }
    return out;
}

/// Only unknowns are left. If they are a few bytes, try all values that matter.
/// Returns whether that covers everything. `rows` are those that it finds.
bool Analyzer::try_all(const Alternative& alt, const std::vector<E>& syms, Solved& out, std::vector<Row>& rows) {
    /// The most combinations to try.
    constexpr size_t MAX_TRIES = 4096;
    const auto stuck = [&](E e) { out.stuck.insert(ar.in_frame_only(e, 0)); };
    // Reads through a table count as unknown until their address is known, so
    // look at what the addresses depend on.
    std::vector<E> atoms;
    for (const E s : syms) {
        if (ar.node(s).op != Op::Load) atoms.push_back(s);
    }
    const bool small = std::all_of(atoms.begin(), atoms.end(), [&](E e) { return ar.bits(e) <= 8; });
    if (atoms.empty() || atoms.size() > 4 || !small) {
        for (const E s : atoms.size() == 1 ? atoms : syms) stuck(s);
        return false;
    }
    const auto trees = alt.trees();
    const auto asked = alt.asked();
    std::vector<std::vector<uint16_t>> choices;
    size_t product = 1;
    if (atoms.size() == 1) {
        auto& all = choices.emplace_back();
        for (unsigned v = 0; v < 1u << ar.bits(atoms[0]); v++) all.push_back(static_cast<uint16_t>(v));
        product = all.size();
    } else {
        std::vector<E> all(trees.begin(), trees.end());
        for (const auto& c : alt.conds) all.push_back(c.first);
        for (const E s : atoms) {
            choices.push_back(telling_values(s, all));
            product *= choices.back().size();
            if (product > MAX_TRIES) {
                for (const E x : syms) stuck(x);
                return false;
            }
        }
    }
    bool all_known = true;
    std::vector<Pin> env(atoms.size());
    for (size_t k = 0; k < product; k++) {
        size_t rest = k;
        for (size_t i = 0; i < atoms.size(); i++) {
            env[i] = {atoms[i], choices[i][rest % choices[i].size()]};
            rest /= choices[i].size();
        }
        const bool ruled_out = std::any_of(alt.conds.begin(), alt.conds.end(), [&](const auto& c) {
            const auto v = ar.eval_env(c.first, env);
            return v && (*v == 1) != c.second;
        });
        if (ruled_out) continue;
        if (alt.checked && ar.eval_env(trees.back(), env) == 0) continue;
        Row row{};
        bool complete = true;
        for (size_t i = 0; i < asked.size() && complete; i++) {
            const auto x = ar.eval_env(asked[i], env);
            complete = x.has_value();
            row[i] = x.value_or(0);
        }
        if (complete) {
            rows.push_back(row);
        } else {
            for (const E s : atoms) stuck(s);
            all_known = false;
        }
    }
    sort_unique(rows);
    const bool unlimited = rows.size() > 64;
    for (const Row& r : rows) {
        const auto [at, fresh] = out.rows.emplace(r, unlimited);
        if (!fresh) at->second = at->second && unlimited;
        out.read_from(alt.start, r);
    }
    return all_known;
}

/// Every bit that could be set in a byte. Nothing if there are too many ways to it, or something on
/// them is not known.
std::optional<uint16_t> Analyzer::possible_bits(E e, const Stores& all) {
    auto& known = known_bits[e];
    if (!known || !still_valid(*known, all)) {
        deps = {};
        max_steps = MAX_STEPS;
        Solved result = solve({e}, {}, all, false, NOBODY);
        known = std::make_unique<const Jump::Cached>(
            Jump::Cached{e, e, {}, std::move(result), std::exchange(deps, {}), walks});
    }
    const Solved& s = known->result;
    if (!s.stuck.empty() || s.truncated || s.half_changed != 0) return std::nullopt;
    uint16_t bits = 0;
    for (const auto& [r, _] : s.rows) bits = static_cast<uint16_t>(bits | r[0]);
    return bits;
}

// ----- Telling code from data -----------------------------------------------

/// Whether the bytes at `at` could be the start of a routine: nothing it jumps to
/// runs into an illegal opcode. Calls end the search, because data may follow
/// them.
bool Analyzer::plausible(Loc at, bool computed) {
    if (rejected.contains(at)) return false;
    if (!computed && addr_of(at) < FIRST_COMPUTED) return reads_well(at) && leads_nowhere_bad(at);
    // Code in RAM can still turn out different.
    if (addr_of(at) >= 0x8000) return starts_well(at) && leads_nowhere_bad(at);
    if (const bool* known = looks_like_code.get(at)) return *known;
    const bool r = starts_well(at) && leads_nowhere_bad(at);
    looks_like_code.insert(at, r);
    return r;
}

/// The byte `k` after `at`, in ROM or in code copied to RAM.
std::optional<uint8_t> Analyzer::byte_near(Loc at, uint16_t k) const {
    const unsigned a = addr_of(at) + k;
    if (a > 0xFFFF) return std::nullopt;
    if (addr_of(at) >= 0x8000) {
        return likely_byte(static_cast<uint16_t>(a));
    }
    if (a >= 0x8000) return std::nullopt;
    return rom->byte(beside(at, static_cast<uint16_t>(a)));
}

bool Analyzer::leads_nowhere_bad(Loc start) const {
    FxSet<Loc> seen;
    std::vector<Loc> todo{start};
    while (!todo.empty()) {
        const Loc at = todo.back();
        todo.pop_back();
        if (seen.size() > 300 || !seen.insert(at)) continue;
        auto i = decode(at, [&](uint16_t k) { return byte_near(at, k); });
        if (!i && addr_of(at) >= 0x8000) {
            // An operand that is filled in at run time.
            const auto op = byte_near(at, 0);
            if (!op || !ram_code.contains(static_cast<uint16_t>(addr_of(at) + 1))) return false;
            i = Instr{at, *op, false, std::max<uint8_t>(length(*op), 1), 0};
            const Flow::Kind kind = i->flow().kind;
            if (kind != Flow::Next && kind != Flow::JumpIf) continue;
            todo.push_back(beside(at, i->next_addr()));
            continue;
        }
        if (!i) return false;
        const Loc next = beside(at, i->next_addr());
        const Flow flow = i->flow();
        const bool known = is_banked(at) || !in_switchable(flow.to);
        switch (flow.kind) {
            case Flow::Illegal: return false;
            case Flow::Next: case Flow::RetIf: todo.push_back(next); break;
            case Flow::JumpIf: todo.push_back(next); [[fallthrough]];
            case Flow::Jump:
                if (known) todo.push_back(loc(bank_of(at), flow.to));
                break;
            default: break;
        }
    }
    return true;
}

/// Whether the bytes at `at` can be the first entries of a table of code addresses.
bool Analyzer::holds_addresses(Loc at, bool several, int depth) const {
    constexpr int MAX_DEPTH = 2;
    if (depth >= MAX_DEPTH) return false;
    for (const uint16_t k : {uint16_t{0}, uint16_t{2}}) {
        if (k != 0 && !several) break;
        const auto lo = byte_near(at, k), hi = byte_near(at, static_cast<uint16_t>(k + 1));
        if (!lo || !hi) return false;
        const uint16_t to = static_cast<uint16_t>(*lo | *hi << 8);
        if (to >= 0x8000 || !starts_well(beside(at, to), depth + 1)) return false;
        // The table is over where its first target starts.
        if (to == addr_of(at) + 2) return true;
    }
    return true;
}

/// What stands behind a call of the routine at `to`. If it was not walked yet, or only as a guess, its
/// instructions still show whether it takes its return address.
Behind Analyzer::behind_call(Loc to) const {
    if (const FuncId* g = by_entry.get(to); g && f[*g].uses_return) return f[*g].behind;
    return takes_return_address(to) ? Behind{Behind::Unknown} : Behind{};
}

/// Whether the code of a routine in ROM takes its own return address from the stack, or looks at it
/// there, and has no way out on which it simply returns. What it calls is taken to leave the stack as
/// it was. Where that cannot be seen, it counts as a routine that returns.
bool Analyzer::takes_return_address(Loc entry, int depth) const {
    // How many calls inside each other are looked at, and how many instructions of one routine.
    constexpr int MAX_DEPTH = 3;
    constexpr size_t MAX_SEEN = 300;
    if (addr_of(entry) >= 0x8000 || depth >= MAX_DEPTH) return false;
    // Each instruction with the number of bytes that were pushed before it.
    FxSet<std::pair<Loc, int>> seen;
    std::vector<std::pair<Loc, int>> todo{{entry, 0}};
    bool takes = false;
    while (!todo.empty()) {
        const auto [at, pushed] = todo.back();
        todo.pop_back();
        if (!seen.insert({at, pushed})) continue;
        if (seen.size() > MAX_SEEN) return false;
        const auto i = decode(at, [&](uint16_t k) { return byte_near(at, k); });
        if (!i) continue;
        const Flow flow = i->flow();
        int now = pushed;
        if (i->is_push()) now += 2;
        if (!i->cb) {
            constexpr uint8_t LD_SP = 0x31, INC_SP = 0x33, DEC_SP = 0x3B, ADD_SP = 0xE8, LD_HL_SP = 0xF8, LD_SP_HL = 0xF9;
            const int offset = static_cast<int8_t>(i->imm);
            if ((i->is_pop() && pushed == 0) || (i->op == LD_HL_SP && offset == pushed)) {
                takes = true;
                continue;
            }
            if (i->is_pop()) now -= 2;
            if (i->op == INC_SP) now--;
            if (i->op == DEC_SP) now++;
            if (i->op == ADD_SP) now -= offset;
            if (i->op == LD_SP || i->op == LD_SP_HL) continue;
        }
        const Loc next = beside(at, i->next_addr());
        const auto go = [&](uint16_t to) {
            if (is_banked(at) || !in_switchable(to)) todo.emplace_back(loc(bank_of(at), to), now);
        };
        switch (flow.kind) {
            case Flow::Ret: case Flow::Reti: case Flow::RetIf:
                if (pushed == 0) return false;
                if (flow.kind == Flow::RetIf) todo.emplace_back(next, now);
                break;
            case Flow::JumpIf: todo.emplace_back(next, now); [[fallthrough]];
            case Flow::Jump: go(flow.to); break;
            case Flow::Call:
                // It does not come back here if the other one does the same.
                if ((is_banked(at) || !in_switchable(flow.to)) && takes_return_address(loc(bank_of(at), flow.to), depth + 1)) break;
                [[fallthrough]];
            case Flow::Next: case Flow::CallIf: todo.emplace_back(next, now); break;
            case Flow::JumpHl: case Flow::Illegal: break;
        }
    }
    return takes;
}

bool Analyzer::starts_well(Loc at, int depth) const { return addr_of(at) >= FIRST_COMPUTED && reads_well(at, depth); }

bool Analyzer::reads_well(Loc at, int depth) const {
    const uint16_t a = addr_of(at);
    // Only the largest controllers and small ROMs can have bank 0 here, and nobody does that.
    if ((is_banked(at) && bank_of(at) == 0) || (a >= 0x104 && a < 0x150)) return false;
    int nops = 0;
    // What follows a call can be a table for the routine called there.
    std::optional<std::pair<Loc, bool>> table;
    const auto no_code = [&] { return table && holds_addresses(table->first, table->second, depth); };
    for (int n = 0; n < 12; n++) {
        const auto i = decode(at, [&](uint16_t k) { return byte_near(at, k); });
        if (!i) return n > 0;
        if (i->op == 0 && !i->cb) nops++;
        const Flow flow = i->flow();
        const Flow::Kind kind = flow.kind;
        // Two of them in a row are never meant.
        const bool filler = i->op == 0xFF && !i->cb && (!calls_38 || byte_near(at, 1) == 0xFF);
        if (kind == Flow::Illegal || filler) return no_code();
        if (kind == Flow::Jump || kind == Flow::Ret || kind == Flow::Reti || kind == Flow::JumpHl) return true;
        at = beside(at, i->next_addr());
        if (kind == Flow::Call && !table && (is_banked(at) || !in_switchable(flow.to))) {
            const Behind next = behind_call(loc(bank_of(at), flow.to));
            // If the routine takes its return address and nothing says how far it moves that, anything
            // can stand here, so nothing speaks against this code any more.
            if (next.what == Behind::Unknown) return true;
            const Loc there = beside(at, static_cast<uint16_t>(addr_of(at) + next.distance));
            if (next.what == Behind::Addresses) table = {there, next.several};
            else at = there;
        }
    }
    return nops < 6 || no_code();
}

// ----- Jump tables ----------------------------------------------------------

/// Whether some jump table is known to start at `at`.
bool Analyzer::starts_table(Loc at) const {
    return std::any_of(tables.begin(), tables.end(), [&](const auto& t) { return t.second.certain && t.second.at == at; });
}

/// Whether a table of addresses has the high byte of each one first. A slot is
/// where the low byte is.
bool Analyzer::high_first(E dest, const Solved& s, std::optional<uint16_t> table_bank) const {
    const Node n = ar.node(ar.eval(dest));
    if (n.op == Op::Concat) {
        const Node hi = ar.node(n.a), lo = ar.node(n.b);
        if (hi.op == Op::Load && lo.op == Op::Load) {
            const auto [x, high_at] = ar.base_offset(hi.a);
            const auto [y, low_at] = ar.base_offset(lo.a);
            if (x == y) return static_cast<uint16_t>(high_at + 1) == low_at;
        }
    }
    // The bytes were read somewhere else, but some addresses are known. A few can
    // match by chance, so none may speak against it.
    size_t high = 0, low = 0;
    for (const auto& [r, _] : s.rows) {
        if (r[2] == 0 || r[2] >= 0x7FFF) continue;
        const Loc at = loc(rom->effective_bank(table_bank.value_or(r[1])), r[2]);
        const bool is_high = entry(at, true) == r[0], is_low = entry(at, false) == r[0];
        high += is_high && !is_low;
        low += is_low && !is_high;
    }
    return high >= 2 && low == 0;
}

uint16_t Analyzer::entry(Loc at, bool high_first) const {
    return static_cast<uint16_t>(rom->byte(at) | rom->byte(high_first ? at - 1 : at + 1) << 8);
}

/// How many bytes of a table are read at most: as far as a byte can select, or a bit more.
static uint32_t longest_table(uint32_t stride) { return stride == 2 ? 0x200 : std::max<uint32_t>(0x300, stride * 0x100); }

/// Whether a table seems to go on at `at`: a good entry, and at most one of the next
/// four is not in use.
template <class F>
static bool goes_on(Loc at, uint32_t stride, F good) {
    int bad = 0;
    for (uint32_t n = 1; n < 5; n++) bad += !good(at + n * stride);
    return good(at) && bad <= 1;
}

/// The last slot of a table of addresses: it ends at the first slot that cannot
/// point to code, at the first routine it points to, or where another table
/// or code that is known for another reason starts. If `start` is only the first slot
/// that was seen, the table can start further in front, and what the entries there
/// point to ends it, too.
Loc Analyzer::table_end(Loc start, bool high_first, JumpId id, bool own_bank, bool first_seen) {
    Loc at = start, end = UINT32_MAX, last = start;
    int holes = 0;
    const auto usable = [&](Loc slot) {
        const Loc to = beside(slot, entry(slot, high_first));
        // From bank 0, or if the jump selects another bank, the target's bank is not known
        // here; any will do.
        if (!is_banked(to) || (is_banked(slot) && own_bank)) return plausible(to);
        for (uint16_t b = 1; b < rom->banks; b++) {
            if (plausible(loc(b, addr_of(to)))) return true;
        }
        return false;
    };
    const auto ends_at = [&](Loc slot) {
        const Loc to = beside(slot, entry(slot, high_first));
        if (to > at && is_banked(to) == is_banked(slot) && (own_bank || !is_banked(to))) end = std::min(end, to);
    };
    const auto code_at = [&](Loc slot) { return code_starts(high_first ? slot - 1 : slot, high_first ? slot : slot + 1, id); };
    const Loc front = loc(bank_of(start), is_banked(start) ? 0x4001 : 0x151);
    for (Loc slot = start - 2; first_seen && start > front && slot >= front && start - slot < 0x200; slot -= 2) {
        if (code_at(slot) || !usable(slot)) break;
        ends_at(slot);
    }
    while (addr_of(at) < 0x7FFF && at < end && at - start < longest_table(2)) {
        if (at != start && starts_table(at)) break;
        // Where code starts, the table is over. But if that code is only a guess and
        // the table goes on well, it is the code that must be wrong.
        if (at != start) {
            const auto code = code_at(at);
            const auto good = [&](Loc slot) { return addr_of(slot) < 0x7FFE && usable(slot); };
            if (code && (*code < GUESS || !goes_on(at, 2, good))) break;
        }
        const uint16_t addr = entry(at, high_first);
        const bool fine = usable(at);
        if (fine) {
            last = at;
            holes = 0;
            ends_at(at);
        } else if ((at == start || addr == 0 || addr == 0xFFFF) && holes < 8) {
            // Unused entries; often the first one.
            holes++;
        } else {
            break;
        }
        at += 2;
    }
    return last;
}

/// Addresses of video memory, the copy of work RAM, sprites and hardware registers.
static bool never_code(uint16_t a) {
    return (a >= 0x8000 && a < 0xA000) || (a >= 0xE000 && a < 0xFF80);
}

/// The same for entries of more than two bytes, whose targets are only known from
/// the values found so far.
Loc Analyzer::wide_table_end(Loc start, uint32_t stride, bool high_first, const Table& table, JumpId id) {
    Loc last = start, end = UINT32_MAX;
    int holes = 0;
    // Where the address is stored as it is, an index that does not occur can be looked up.
    const bool plain = std::all_of(table.begin(), table.end(), [&](const auto& row) {
        const uint16_t here = entry(row.first, high_first);
        return std::all_of(row.second.begin(), row.second.end(), [&](const auto& t) { return addr_of(t.first) == here; });
    });
    for (Loc at = start; at < end && at - start < longest_table(stride) && holes < 4 && (at == start || !starts_table(at)); at += stride) {
        // The other bytes of an entry can be on either side.
        if (at != start) {
            const auto code = code_starts(at - stride + 2, at + 1, id);
            const auto good = [&](Loc slot) {
                const auto row = table.find(slot);
                return row == table.end() || std::any_of(row->second.begin(), row->second.end(), [&](const auto& t) { return plausible(t.first); });
            };
            if (code && (*code < GUESS || !goes_on(at, stride, good))) break;
        }
        const auto slot = table.find(at);
        if (slot == table.end()) {
            if (plain && never_code(entry(at, high_first))) break;
            continue;  // other indexes that never occur say nothing
        }
        const auto& tos = slot->second;
        if (std::any_of(tos.begin(), tos.end(), [&](const auto& t) { return plausible(t.first); })) {
            last = at;
            holes = 0;
            // The code that the table leads to is often right behind it.
            for (const auto& [to, _] : tos) {
                if (to > at && bank_of(to) == bank_of(at)) end = std::min(end, to);
            }
        } else if (std::all_of(tos.begin(), tos.end(), [](const auto& t) { return never_code(addr_of(t.first)); })) {
            // Not an address at all, and not an unused entry either.
            break;
        } else {
            holes++;
        }
    }
    return last;
}

/// Whether one of the conditions is about a byte that was read through a pointer.
bool Analyzer::checks_a_byte(const Conds& conds) const {
    return std::any_of(conds.begin(), conds.end(), [&](const auto& c) {
        const auto syms = ar.symbols(c.first);
        return std::any_of(syms.begin(), syms.end(), [&](E x) { return ar.node(x).op == Op::Load && ar.bits(x) <= 8; });
    });
}

/// Values of (destination, bank registers, table address) for a jump. `hard` ones
/// have run out of steps before.
Solved Analyzer::solve_target(E dest, E bank, const Conds& conds, const Stores& all, bool hard, ScopeId seen_from) {
    // What a handler can store on several ways through it can be so much that the search finds
    // less than without it. So this comes second, and counts only if it gets to the end.
    follow_ways = saw_ways = false;
    Solved s = search_target(dest, bank, conds, all, hard, seen_from);
    if (!saw_ways || s.truncated || !s.stuck.empty()) return s;
    follow_ways = true;
    Solved more = search_target(dest, bank, conds, all, hard, seen_from);
    follow_ways = false;
    if (!more.truncated && more.stuck.empty()) return more;
    s.half_changed |= BY_MANY_WAYS;
    return s;
}

Solved Analyzer::search_target(E dest, E bank, const Conds& conds, const Stores& all, bool hard, ScopeId seen_from) {
    const E zero = ar.k(0);
    // The bank only matters for destinations in switchable ROM, and for reads
    // from it, which already refer to the bank themselves.
    const auto known = ar.as_const(dest);
    const bool fixed = known && !in_switchable(*known);
    if (fixed) bank = zero;
    if (auto rows = limited_values(dest, bank, conds, true)) {
        Solved s;
        for (const Row& r : *rows) s.rows.emplace(r, false);
        if (const auto slot = table_read(dest)) s.base = table_base(*slot);
        return s;
    }
    in_scope = !hard;
    saw_checks = false;
    if (!fixed && !ar.as_const(bank)) {
        // The bank can take many paths to find out. Often it does not matter.
        Solved s = solve({dest, zero, zero}, conds, all, true, seen_from);
        const bool matters = std::any_of(s.rows.begin(), s.rows.end(), [](const auto& r) {
            return in_switchable(r.first[0]) || in_switchable(r.first[2]);
        });
        if (!s.rows.empty() && !matters && !s.truncated && s.stuck.empty()) {
            in_scope = true;
            return s;
        }
    }
    Solved s = solve({dest, bank, zero}, conds, all, true, seen_from);
    if (in_scope && (s.truncated || !s.stuck.empty())) {
        // Following every read to the scope it happens in can take too long.
        in_scope = false;
        s = solve({dest, bank, zero}, conds, all, true, seen_from);
    }
    if (s.rows.empty() && !fixed && !ar.as_const(bank)) {
        // Perhaps only the bank is unknown; that is fine below $4000.
        Solved t = solve({dest, zero, zero}, conds, all, true, seen_from);
        std::erase_if(t.rows, [](const auto& r) { return in_switchable(r.first[0]); });
        s.rows = std::move(t.rows);
        s.rounds = std::move(t.rounds);
        s.any_round = s.any_round || t.any_round;
        s.half_changed |= t.half_changed;
    }
    in_scope = true;
    if (s.truncated || !s.stuck.empty()) {
        if (auto rows = limited_values(dest, bank, conds, false)) {
            s.rows.clear();
            for (const Row& r : *rows) s.rows.emplace(r, false);
            s.rounds.clear();
            s.stuck.clear();
            s.rest.clear();
            s.truncated = s.assumed = s.rest_lost = false;
            s.half_changed = 0;
        } else if (saw_checks) {
            // The check may only be of use after a step back, where paths have met since.
            in_scope = false;
            by_checks = true;
            Solved t = solve({dest, bank, zero}, conds, all, true, seen_from);
            by_checks = false;
            in_scope = true;
            if (!t.truncated && t.stuck.empty() && !t.rows.empty()) s = std::move(t);
        }
    }
    if (!known && (s.truncated || !s.stuck.empty())) {
        // Too many ways lead to the index, but if the program masks it, few values are left,
        // wherever it comes from.
        const auto all_found = [](const Solved& x) { return !x.truncated && x.stuck.empty() && !x.rows.empty(); };
        in_scope = false;
        max_steps = MAX_STEPS;
        by_masks = true;
        // Again, often the bank does not matter.
        const bool any_bank = !ar.as_const(bank);
        Solved t = solve({dest, any_bank ? zero : bank, zero}, conds, all, true, seen_from);
        const bool matters = any_bank && std::any_of(t.rows.begin(), t.rows.end(), [](const auto& r) {
            return in_switchable(r.first[0]) || in_switchable(r.first[2]);
        });
        if (all_found(t) && matters) t = solve({dest, bank, zero}, conds, all, true, seen_from);
        by_masks = false;
        in_scope = true;
        if (all_found(t)) {
            s = std::move(t);
            s.masked = true;
        }
    }
    return s;
}

/// What the program makes of the byte `sym` before it reads anything with it: the addresses of
/// the first reads, and trees that need none.
std::vector<E> Analyzer::first_uses(std::span<const E> trees, E sym) const {
    constexpr uint8_t DIRECT = 1, READ = 2;
    std::vector<E> out;
    FxMap<E, uint8_t> known;
    const std::function<uint8_t(E)> how = [&](E e) -> uint8_t {
        if (e == sym) return DIRECT;
        if (const uint8_t* before = known.get(e)) return *before;
        const Node n = ar.node(e);
        const std::array<uint32_t, 3> parts{n.a, n.b, n.c};
        uint8_t all = 0;
        for (int i = 0; i < arity(n.op); i++) all |= how(static_cast<E>(parts[i]));
        if (n.op == Op::Load && all != 0) {
            if (all & DIRECT) out.push_back(n.a);
            all = READ;
        }
        known.insert(e, all);
        return all;
    };
    for (const E e : trees) {
        if (how(e) & DIRECT) out.push_back(e);
    }
    sort_unique(out);
    return out;
}

/// The program often reads an index from memory and checks it before it uses it.
/// Then it does not matter what is in memory: try all values of that byte that
/// pass the checks. Nothing if that leaves too many or does not settle everything,
/// or, with `checked`, if there is no check. With `any`, the byte does not have to come from
/// memory, but the program has to mask it: few values are left before the first one is used to
/// read something. That what is read there repeats itself says nothing about the index. There are
/// no rows then if the conditions leave no value at all: this way is ruled out, such as that a
/// small index carries into the high byte of an address.
std::optional<std::vector<Row>> Analyzer::rows_of_checks(std::span<const E> trees, const Conds& conds, bool checked,
                                                         bool any) const {
    constexpr size_t MAX_ROWS = 64;
    std::optional<std::vector<Row>> best;
    std::vector<std::pair<const std::pair<E, bool>*, std::vector<E>>> checks;
    for (const auto& c : conds) {
        if (ar.weight(c.first) <= MAX_COND) checks.emplace_back(&c, ar.symbols(c.first));
    }
    for (const E sym : ar.symbols(trees)) {
        if ((!any && ar.node(sym).op != Op::Load) || ar.bits(sym) > 8) continue;
        std::vector<Row> rows;
        Conds about;
        for (const auto& [c, needs] : checks) {
            if (contains(needs, sym)) about.push_back(*c);
        }
        bool complete = true, limited = false;
        const std::vector<E> first = any ? first_uses(trees, sym) : std::vector<E>{};
        std::set<std::vector<uint16_t>> used;
        for (unsigned v = 0; v < 0x100 && complete; v++) {
            FxMap<E, std::optional<uint16_t>> memo;
            const auto eval = [&](E e) { return ar.eval_with(e, sym, static_cast<uint16_t>(v), memo); };
            const bool ruled_out = std::any_of(about.begin(), about.end(), [&](const auto& c) {
                const auto k = eval(c.first);
                return k && (*k == 1) != c.second;
            });
            limited = limited || ruled_out;
            if (ruled_out) continue;
            if (any) {
                std::vector<uint16_t> use;
                for (const E e : first) use.push_back(eval(e).value_or(0));
                used.insert(std::move(use));
                complete = used.size() <= MAX_ROWS;
                if (!complete) break;
            }
            Row row{};
            for (size_t i = 0; i < trees.size() && complete; i++) {
                const auto x = eval(trees[i]);
                complete = x.has_value();
                row[i] = x.value_or(0);
            }
            rows.push_back(row);
            if (rows.size() <= MAX_ROWS) continue;
            sort_unique(rows);
            complete = rows.size() <= MAX_ROWS;
        }
        sort_unique(rows);
        if (any && complete && rows.empty()) return rows;
        if (checked && !limited) continue;
        if (complete && !rows.empty() && (!best || rows.size() < best->size())) best = std::move(rows);
    }
    return best;
}

std::optional<std::vector<Row>> Analyzer::limited_values(E dest, E bank, const Conds& conds, bool checked) const {
    const E zero = ar.k(0);
    const E slot = table_read(dest).value_or(zero);
    const auto attempt = [&](E in_bank) { return rows_of_checks(std::array<E, 3>{dest, in_bank, slot}, conds, checked); };
    auto best = attempt(bank);
    if (!best && !ar.as_const(bank)) {
        best = attempt(zero);
        // The bank does not matter below $4000.
        const bool fine = best && std::none_of(best->begin(), best->end(), [](const Row& r) {
            return in_switchable(r[0]) || in_switchable(r[2]);
        });
        if (!fine) best.reset();
    }
    return best;
}

/// Whether a tree is a word in RAM that interrupts or pointers change.
bool Analyzer::is_shared_word(E e) const {
    const Node n = ar.node(e);
    if (n.op != Op::Concat) return false;
    const Node hi = ar.node(n.a), lo = ar.node(n.b);
    return hi.op == Op::Vol && lo.op == Op::Vol && hi.b == lo.b + 1;
}

/// Whether a good part of the targets are in the middle of the instruction at
/// another one.
bool Analyzer::overlap(const Targets& targets) const {
    size_t inside = 0;
    std::optional<Loc> end;
    for (const auto& [t, _] : targets) {
        if (end && t < *end) {
            inside++;
            continue;
        }
        const auto i = decode(t, [&](uint16_t k) { return byte_near(t, k); });
        end = i ? std::optional(t + i->len) : std::nullopt;
    }
    return inside >= 4 && inside * 4 >= targets.size();
}

/// The numbers among what a bank can be where paths of the same routine meet. With `callers`,
/// also those that calls hand over to it, without calls that are more of a guess than the routine.
/// With `before_calls`, what a call or another task leaves counts as what was selected before.
/// `all` says whether there is nothing else on any of the paths.
std::vector<uint16_t> Analyzer::selected_banks(E bank, bool callers, bool before_calls, bool* all) {
    std::vector<uint16_t> out;
    bank = ar.eval(bank);
    // Few cartridges have so many banks that the upper half matters.
    const Node halves = ar.node(bank);
    const bool split = halves.op == Op::Concat;
    const uint16_t upper = split ? static_cast<uint16_t>(ar.as_const(halves.a).value_or(0) << 8) : uint16_t{0};
    std::vector<E> todo{split ? halves.b : bank};
    FxSet<E> seen;
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        if (!seen.insert(e)) continue;
        if (const auto v = ar.as_const(e)) {
            out.push_back(static_cast<uint16_t>(upper | *v));
            continue;
        }
        const Node n = ar.node(e);
        // The number that it has left in a cell and reads again. A handler hardly ever comes between.
        if (n.op == Op::Vol) {
            todo.push_back(ar.eval(n.a));
        } else if (callers && n.op == Op::In && n.b < NREG) {
            const bool guess = !certain.contains(f[n.a].first());
            for (const SiteId x : f[n.a].callers) {
                if (guess || certain.contains(sites[x].scope)) todo.push_back(ar.eval(sites[x].state.r[n.b]));
            }
        } else if (before_calls && n.op == Op::Out && n.b < NREG) {
            todo.push_back(ar.eval(sites[n.a].state.r[n.b]));
        } else if (n.op == Op::Phi && n.b < NREG) {
            for (const Edge* x : arrivals(n.a)) todo.push_back(ar.eval(x->state.r[n.b]));
            // A loop can lead back to where the routine starts.
            if (at_entry(sc[n.a])) todo.push_back(ar.eval(f[sc[n.a].func].init.r[n.b]));
        } else if (all) {
            *all = false;
        }
    }
    sort_unique(out);
    return out;
}

/// The banks that were selected before the last calls on the way to a jump. Most routines
/// that change the bank select the old one again at their end.
std::vector<uint16_t> Analyzer::banks_before_calls(JumpId id) {
    std::vector<uint16_t> out;
    std::vector<ScopeId> todo{jumps[id].scope};
    for (size_t i = 0; i < todo.size() && i < 64; i++) {
        const Scope& x = sc[todo[i]];
        const auto known = std::find_if(x.sites.rbegin(), x.sites.rend(), [&](SiteId s) { return ar.as_const(sites[s].state.bank_expr(ar)).has_value(); });
        if (known != x.sites.rend()) {
            out.push_back(*ar.as_const(sites[*known].state.bank_expr(ar)));
            continue;
        }
        for (const ScopeId p : x.parents) {
            if (!sc[p].dead && !contains(todo, p)) todo.push_back(p);
        }
    }
    sort_unique(out);
    return out;
}

/// The bank that is selected in a scope, if there is only one number that it is known to be
/// there. It can still be something else on ways where it is not known.
std::optional<uint16_t> Analyzer::known_bank(ScopeId s) {
    if (!sc[s].entry) return std::nullopt;
    const E bank = ar.eval(sc[s].entry->bank_expr(ar));
    // Not if it changes in between.
    const auto same = [&](const Edge& e) { return ar.eval(e.state.bank_expr(ar)) == bank; };
    if (!std::all_of(sc[s].succ.begin(), sc[s].succ.end(), same)) return std::nullopt;
    const auto all = selected_banks(bank, true);
    return all.size() == 1 ? std::optional(rom->effective_bank(all[0])) : std::nullopt;
}

/// Targets that callers of the routine hand over as plain numbers, bank included. If
/// the call itself is no guess, neither is where it leads, whatever may be unclear
/// about other callers.
std::set<Loc> Analyzer::given_targets(JumpId id) {
    std::set<Loc> out;
    const Jump& j = jumps[id];
    if (f[j.func].kind.tag != Kind::Routine) return out;
    for (const SiteId x : f[j.func].callers) {
        const Site& site = sites[x];
        const uint32_t* unsure = doubt.get(site.scope);
        if (!unsure || *unsure >= GUESS || sc[site.scope].dead) continue;
        FxMap<E, E> memo;
        auto given = [&](E, const Node& n) -> std::optional<E> {
            if (n.op != Op::In || n.a != j.func || n.b == KEY_RET) return std::nullopt;
            // What the caller has read is not what the routine reads itself.
            return ar.in_frame_only(ar.eval(handed_over(site, n.b)), 1);
        };
        const auto to = ar.number(ar.subst(ar.eval(j.dest), memo, given));
        if (!to) continue;
        const auto regs = ar.number(ar.subst(ar.eval(j.bank), memo, given));
        if (in_switchable(*to) && !regs) continue;
        const bool ruled_out = std::any_of(j.conds.begin(), j.conds.end(), [&](const auto& c) {
            const auto v = ar.number(ar.subst(c.first, memo, given));
            return v && (*v == 1) != c.second;
        });
        const Loc at = loc(in_switchable(*to) ? rom->effective_bank(*regs) : uint16_t{0}, *to);
        if (!ruled_out && *to < 0x8000 && plausible(at)) out.insert(at);
    }
    return out;
}

/// The bank that the jump goes to with what the code in `s` stores. Nothing if that is not known.
std::optional<uint16_t> Analyzer::bank_along(const Jump& j, ScopeId s) {
    FxMap<E, E> memo;
    const auto stored = [&](E, const Node& n) -> std::optional<E> {
        std::optional<E> out;
        if (!is_symbol(n.op) || !is_mem(n.b)) return out;
        const auto cells = leads.banks.alike(n.b);
        for (const auto& [k, e] : sc[s].writes) {
            if (!contains(cells, k)) continue;
            const E v = ar.eval(e);
            // Else there is no telling which of them belongs to the address.
            if (out && *out != v) return std::nullopt;
            out = v;
        }
        return out;
    };
    const auto n = ar.number(ar.subst(ar.eval(j.bank), memo, stored));
    return n ? std::optional(rom->effective_bank(*n)) : std::nullopt;
}

/// The banks that go with addresses which the jump finds in two cells, but which no path to it has
/// left there itself: a handler or another task has. What stores the bank along with the address says
/// which one it is. `own` are those that the paths select, for another address, and they only count
/// here if some code stores the address alone. Leaves out addresses of which nothing is known.
std::map<uint16_t, std::set<uint16_t>> Analyzer::banks_of_others(const Jump& j, const std::set<uint16_t>& own) {
    std::map<uint16_t, std::set<uint16_t>> out;
    const Node word = ar.node(ar.eval(j.dest));
    if (word.op != Op::Concat) return out;
    const Node hi = ar.node(word.a), lo = ar.node(word.b);
    if (!is_symbol(hi.op) || !is_symbol(lo.op) || !is_mem(lo.b) || hi.b != lo.b + 1) return out;
    bool known = true;
    const auto highs = selected_banks(word.a, false, false, &known), lows = selected_banks(word.b, false, false, &known);
    if (!known) return out;
    std::set<uint16_t> open;
    for (const auto& [n, who, _] : in_any_bank(neighbors.numbers, lo.b)) {
        if (!in_switchable(n) || (contains(highs, static_cast<uint16_t>(n >> 8)) && contains(lows, static_cast<uint16_t>(n & 0xFF)))) continue;
        if (const auto bank = bank_along(j, who)) out[n].insert(*bank);
        else open.insert(n);
    }
    for (auto& [n, banks] : out) {
        if (open.contains(n)) banks.insert(own.begin(), own.end());
    }
    return out;
}

/// Those of the targets that code which is no guess stores as one number in the two cells that the
/// jump reads, with that code. They are no mix-up of unrelated bytes, whatever else the search
/// finds. But if such a number is no code, the cells are also used for something else. If the bank
/// can change, the same code has to store it, too.
std::map<Loc, std::vector<ScopeId>> Analyzer::stored_whole(const Jump& j, const std::set<Loc>& found) {
    const Node word = ar.node(ar.eval(j.dest));
    if (j.kind == JumpKind::Ret || word.op != Op::Concat) return {};
    const Node hi = ar.node(word.a), lo = ar.node(word.b);
    if (!is_symbol(hi.op) || !is_symbol(lo.op) || !is_mem(lo.b) || hi.b != lo.b + 1) return {};
    const auto numbers = in_any_bank(neighbors.numbers, lo.b);
    std::map<uint16_t, std::vector<ScopeId>> by;
    for (const auto& [n, who, sure] : numbers) {
        if (!sure) continue;
        if (n != 0 && !in_switchable(n) && !plausible(n) && !rejected.contains(n)) return {};
        by[n].push_back(who);
    }
    std::map<Loc, std::vector<ScopeId>> out;
    for (const Loc t : found) {
        const auto same = by.find(addr_of(t));
        if (same == by.end()) continue;
        std::vector<ScopeId> who = same->second;
        if (is_banked(t)) std::erase_if(who, [&](ScopeId s) { return bank_along(j, s) != static_cast<uint16_t>(bank_of(t)); });
        if (!who.empty()) out.emplace(t, std::move(who));
    }
    return out;
}

/// The addresses that are jump instructions in a row, if the code there is used as a table.
/// Empty if there is no such row, or more than one.
std::set<Loc> Analyzer::row_of_jumps(const Targets& to) const {
    constexpr uint8_t JP = 0xC3;
    constexpr Loc LENGTH = 3;
    constexpr size_t MIN_ROW = 3;
    const auto is_jump = [&](Loc at) { return addr_of(at) < 0x7FFE && to.contains(at) && rom->byte(at) == JP; };
    std::set<Loc> out;
    for (const auto& [first, _] : to) {
        if (!is_jump(first) || (addr_of(first) >= LENGTH && is_jump(first - LENGTH))) continue;
        std::set<Loc> row;
        for (Loc at = first; is_jump(at); at += LENGTH) row.insert(at);
        if (row.size() < MIN_ROW) continue;
        if (!out.empty()) return {};
        out = std::move(row);
    }
    return out;
}

/// Adds the entries between those that were found, for a table whose entries hold more
/// than an address. The bank can be one of the other bytes. Returns whether there are any.
bool Analyzer::fill_gaps(Table& table, const Solved& s, const std::function<Loc(const Row&)>& slot, uint32_t stride, bool high_first) {
    constexpr size_t MIN_KNOWN = 3;
    if (table.size() < MIN_KNOWN) return false;
    // Each entry that was found has to agree on where the bank is.
    const int from = high_first ? -1 : 0;
    std::optional<uint16_t> fixed;
    bool one_bank = true;
    std::vector<int> places;
    for (int k = from + 2 - static_cast<int>(stride); k < from + static_cast<int>(stride); k++) {
        if (k != from && k != from + 1) places.push_back(k);
    }
    for (const auto& [r, _] : s.rows) {
        if (r[2] == 0 || r[2] >= 0x8000 || !in_switchable(r[0])) continue;
        const uint16_t bank = rom->effective_bank(r[1]);
        one_bank = one_bank && fixed.value_or(bank) == bank;
        fixed = bank;
        std::erase_if(places, [&](int k) { return rom->effective_bank(rom->byte(slot(r) + k)) != bank; });
    }
    if (!fixed || (places.empty() && !one_bank)) return false;
    const auto target = [&](Loc at) {
        const uint16_t to = entry(at, high_first);
        if (!in_switchable(to)) return loc(0, to);
        return loc(places.empty() ? *fixed : rom->effective_bank(rom->byte(at + places.front())), to);
    };
    std::vector<std::pair<Loc, Loc>> more;
    for (auto low = table.begin(), high = std::next(low); high != table.end(); low = high++) {
        const Loc gap = high->first - low->first;
        if (gap <= stride || gap % stride != 0 || gap >= 0x100) continue;
        std::vector<std::pair<Loc, Loc>> here;
        size_t bad = 0;
        for (Loc at = low->first + stride; at < high->first; at += stride) {
            const Loc to = target(at);
            // Another table starts here.
            if (s.bases.contains(addr_of(at))) bad = gap;
            if (addr_of(to) < 0x8000 && plausible(to)) {
                here.emplace_back(at, to);
            } else {
                bad++;
            }
        }
        if (bad * 4 <= here.size()) more.insert(more.end(), here.begin(), here.end());
    }
    for (const auto& [at, to] : more) table[at].emplace_back(to, true);
    return !more.empty();
}

/// A loop that clears memory changes one byte after the other, so for a moment only half of
/// an address is left. Nothing jumps there then. If that explains every value that is no
/// code, drops the targets that are such halves and returns how many values it explains.
size_t Analyzer::drop_half_cleared(Targets& out, const std::set<Loc>& nonsense) const {
    const auto hi = [](Loc t) { return static_cast<uint8_t>(addr_of(t) >> 8); };
    const auto lo = [](Loc t) { return static_cast<uint8_t>(addr_of(t)); };
    for (const Loc fill : nonsense) {
        const uint8_t b = lo(fill);
        if (hi(fill) != b) continue;
        std::bitset<0x100> high, low;
        std::set<uint16_t> whole;
        for (const auto& [t, _] : out) {
            if (hi(t) == b || lo(t) == b) continue;
            high.set(hi(t));
            low.set(lo(t));
            whole.insert(addr_of(t));
        }
        // If nearly every high byte comes with every low one, these are bytes that have
        // nothing to do with each other.
        if (whole.empty() || whole.size() >= high.count() + low.count()) continue;
        const auto half = [&](Loc t) {
            const uint8_t h = hi(t), l = lo(t);
            return (h == b && low[l]) || (l == b && high[h]);
        };
        if (!std::all_of(nonsense.begin(), nonsense.end(), [&](Loc t) { return t == fill || half(t); })) continue;
        // What the program stores as a whole is no mixture.
        std::erase_if(out, [&](const auto& t) { return half(t.first) && !stored_words.contains(addr_of(t.first)); });
        return nonsense.size();
    }
    return 0;
}

/// Whether so many different instructions could be around `at` that this is no code. Once it
/// is, it stays that way, because no version is ever forgotten.
bool Analyzer::is_changing_data(uint16_t at) const {
    size_t more = 0;
    std::optional<uint16_t> last;
    const uint16_t from = static_cast<uint16_t>(at - AROUND);
    for (auto x = version_ids.lower_bound({from, uint16_t{0}}); x != version_ids.end() && x->first.first <= uint32_t{at} + AROUND; ++x) {
        if (last == x->first.first) more++;
        last = x->first.first;
    }
    return more > MAX_VERSIONS_AROUND;
}

/// Whether control gets to an instruction in RAM without relying on a guess. That it is not
/// certain which one it is makes its scope one, so the scope alone does not tell.
bool Analyzer::is_certain_way(JumpId id) const {
    const ScopeId s = jumps[id].scope;
    if (certain.contains(s)) return true;
    const auto first = std::find_if(sc[s].jumps.begin(), sc[s].jumps.end(), [&](JumpId x) { return jumps[x].kind == JumpKind::Code; });
    return certain_ways.contains(s) && first != sc[s].jumps.end() && *first == id;
}

/// Which instructions can be at a place in RAM, going by the values that its first byte has on
/// the ways there. If not all of those are known, the numbers that are stored there anywhere
/// are the best guess.
Found Analyzer::find_versions(JumpId id, const Solved& s) {
    const bool second = jumps[id].second;
    const uint16_t start = addr_of(jumps[id].loc), at = static_cast<uint16_t>(start + second);
    const auto version_with = [&](uint8_t op) { return version(start, static_cast<uint16_t>(second ? 0xCB00 | op : op)); };
    if (is_changing_data(start)) {
        // Unless there is a routine that is only copied there once, among cells that are variables.
        Targets out;
        const auto likely = likely_byte(at);
        const auto to = likely && *likely != 0 ? version_with(*likely) : std::nullopt;
        if (to && opt.guess && is_certain_way(id)) out.emplace(*to, Proof::Guess);
        return {std::move(out), true, false, false, false,
                std::format("more than {} different instructions could be around here, which looks like data", MAX_VERSIONS_AROUND)};
    }
    const RamByte* known = stored_in(at);
    const std::vector<uint8_t> numbers = known ? known->numbers : std::vector<uint8_t>{};
    std::vector<uint8_t> guessed = known ? known->guessed : std::vector<uint8_t>{};
    std::set<uint8_t> found;
    for (const auto& [r, _] : s.rows) found.insert(static_cast<uint8_t>(r[0]));
    // Memory that was cleared is no code.
    if (!second && !contains(numbers, uint8_t{0})) found.erase(0);
    // Without an end to it, what is stored there now would bring other code in each pass.
    if (s.restless) found.clear();
    bool all = !s.truncated && s.stuck.empty() && !s.assumed && !s.by_pointer && !s.restless && s.half_changed == 0 && !found.empty();
    const bool only = known && !known->more && !numbers.empty();
    if (all) std::erase_if(guessed, [&](uint8_t v) { return !found.contains(v); });
    if (only) {
        // Nothing else is ever stored here, except by code that is only a guess.
        std::erase_if(found, [&](uint8_t v) { return !contains(numbers, v); });
        if (!all || found.empty()) found.insert(numbers.begin(), numbers.end());
        all = true;
    }
    // They have to go with the byte that this version of the code starts with.
    std::set<uint8_t> fits;
    for (const uint8_t v : found) {
        if (goes_with(versions[version_of(jumps[id].loc)], at, v)) fits.insert(v);
    }
    if (!fits.empty()) found = std::move(fits);
    std::string why;
    const auto note = [&](const std::string& text) {
        if (!why.empty()) why += "; ";
        why += text;
    };
    if (!only && !s.stuck.empty()) {
        std::string names;
        int n = 0;
        for (const E e : s.stuck) {
            if (n++ == 4) break;
            if (!names.empty()) names += ", ";
            names += show(e);
        }
        note("depends on " + names);
    }
    if (s.restless) note("what is stored here kept changing");
    else if (!only && s.truncated) note("too many combinations to try them all");
    if (!only && s.half_changed != 0) note("what a handler can store here was not followed on all ways");
    if (!only && s.by_pointer) {
        note(numbers.empty() ? "stores through pointers can lead here" : "not only numbers are stored here");
        if (!numbers.empty() || found.size() > 1) found.clear();
    }
    if (found.size() > MAX_VERSIONS) {
        note(std::format("{} different bytes can be here", found.size()));
        found.clear();
        all = false;
    }
    if (!all) {
        // What is stored as a number is more likely to be code than what is calculated.
        if (found.size() + numbers.size() > MAX_VERSIONS) found.clear();
        if (numbers.size() <= MAX_VERSIONS) found.insert(numbers.begin(), numbers.end());
        else note(std::format("{} different numbers are stored here", numbers.size()));
        // There can still be only one that was copied here. The others are a variable then.
        const auto likely = likely_byte(at);
        if (found.empty() && likely && *likely != 0 && is_certain_way(id)) found.insert(*likely);
    }
    if (found.size() > 1 && !is_certain_way(id)) {
        // Code that is only a guess often leads into data. To follow what could be there would turn
        // one mistake into many.
        note(std::format("{} different instructions could be here, but the way here is a guess itself", found.size()));
        found.clear();
        all = false;
    }
    Targets out;
    size_t bad = 0;
    for (const uint8_t op : found) {
        const auto to = version_with(op);
        if (!to || (!second && length(op) == 0) || rejected.contains(*to)) {
            bad++;
            continue;
        }
        out.emplace(*to, Proof::Proven);
    }
    if (bad > 0) note(std::format("{} other bytes that can be here are no code", bad));
    all = all && bad == 0;
    // That does not make the others less certain, but it can be real code.
    for (const uint8_t v : guessed) {
        if (!opt.guess || !is_certain_way(id) || v == 0 || !goes_with(versions[version_of(jumps[id].loc)], at, v)) continue;
        const auto to = version_with(v);
        if (to && (second || length(v) != 0) && !rejected.contains(*to)) out.emplace(*to, Proof::Guess);
    }
    if (!all) {
        for (auto& [_, proof] : out) proof = Proof::Guess;
        if (!opt.guess) out.clear();
        if (why.empty()) note("what is stored here is not known");
    }
    if (not_counted.contains(at)) {
        note("code that is only a guess stores something else here");
        all = false;
    }
    return {std::move(out), true, all, false, false, why.empty() ? std::nullopt : std::optional(std::move(why))};
}

/// Where an indirect jump can go, and why that list may be incomplete.
/// With `one_bank`, that is only assumed to be selected.
Found Analyzer::find_targets(JumpId id, const Solved& s, std::optional<uint16_t> one_bank) {
    if (jumps[id].kind == JumpKind::Code) return find_versions(id, s);
    Targets out;
    Table table;
    std::set<Loc> nonsense;
    // The table can be in another bank than the targets.
    const auto read = table_load(jumps[id].dest);
    const bool same_bank = !read || ar.eval(ar.node(*read).b) == ar.eval(jumps[id].bank);
    const auto table_bank = same_bank ? std::nullopt : ar.as_const(ar.eval(ar.node(*read).b));
    const auto slot = [&](const Row& r) { return loc(rom->effective_bank(table_bank.value_or(r[1])), r[2]); };
    const bool high = high_first(jumps[id].dest, s, table_bank);
    // If the jump itself names the page, all rows are from one table, however they were found.
    const auto own_slot = table_read(ar.eval(jumps[id].dest));
    const uint16_t own_start = own_slot ? table_in_page(*own_slot) : 0;
    // The sets can know all values of an address, but not from which slot each of them is. If
    // the table ends where code starts that is there without this jump, then what is not in
    // front of that is no target.
    std::map<Loc, std::map<uint16_t, Loc>> own_tables;
    const auto own_table = [&](uint16_t bank) -> const std::map<uint16_t, Loc>& {
        const Loc start = loc(rom->effective_bank(table_bank.value_or(bank)), own_start);
        const auto [at, fresh] = own_tables.try_emplace(start);
        if (fresh) {
            const Loc end = table_end(start, high, id, !table_bank);
            if (code_without(end + 1 + !high, end + 2 + !high, id)) {
                for (Loc x = start; x <= end; x += 2) at->second.emplace(entry(x, high), x);
            }
        }
        return at->second;
    };
    bool behind = false;
    // Whether each target was only found by going around a loop: see `Solved::rounds`.
    std::map<Loc, bool> by_rounds;
    // The two bytes of an address in RAM and the instruction have to go together.
    const Jump& patched = jumps[id];
    const auto cell_of = [&](E e) { return is_symbol(ar.node(e).op) ? ar.node(e).b : Key{NREG}; };
    const Node word = ar.node(patched.dest);
    const uint16_t at_low = static_cast<uint16_t>(addr_of(patched.loc) + 1), at_high = static_cast<uint16_t>(at_low + 1);
    const bool in_ram = patched.kind == JumpKind::Vector && at_low > 0x8000 && at_low < 0xFFFE && word.op == Op::Concat &&
                        cell_of(word.b) == plain_cell(at_low) && cell_of(word.a) == plain_cell(at_high);
    const auto belongs = [&](const Row& r) {
        const uint8_t low = static_cast<uint8_t>(r[0]), high = static_cast<uint8_t>(r[0] >> 8);
        const auto& start = versions[version_of(patched.loc)];
        return can_be_together(at_low, low, at_high, high) && goes_with(start, at_low, low) && goes_with(start, at_high, high);
    };
    const bool some_fit = in_ram && std::any_of(s.rows.begin(), s.rows.end(), [&](const auto& row) { return belongs(row.first); });
    for (const auto& [r, unlimited] : s.rows) {
        if (some_fit && !belongs(r)) continue;
        const Loc to = loc(rom->effective_bank(r[1]), r[0]);
        if (r[2] == 0 && own_start >= 0x100 && own_start < 0x8000) {
            if (const auto& entries = own_table(r[1]); !entries.empty()) {
                const auto at = entries.find(r[0]);
                if (at == entries.end()) {
                    behind = true;
                } else {
                    table[at->second].emplace_back(to, unlimited);
                }
                continue;
            }
        }
        if (r[2] != 0 && r[2] < 0x8000) {
            table[slot(r)].emplace_back(to, unlimited);
        } else if (plausible(to) || (in_ram && plausible(to, false) && leads_there_first(patched, r[0]))) {
            out.insert_or_assign(to, Proof::Proven);
            const auto [known, fresh] = by_rounds.emplace(to, true);
            known->second = known->second && s.rounds.contains(r);
        } else {
            nonsense.insert(to);
        }
    }
    // If an address was put together from two places, one half of it can come from ROM while the
    // other is anything. Different addresses come from the same place then, so that is no entry
    // of a table. They count like those from anywhere else.
    bool halves = false;
    std::erase_if(table, [&](const auto& row) {
        const auto& tos = row.second;
        if (std::all_of(tos.begin(), tos.end(), [&](const auto& t) { return addr_of(t.first) == addr_of(tos[0].first); })) return false;
        for (const auto& [to, any_index] : tos) {
            halves = halves || any_index;
            if (plausible(to)) {
                out.insert_or_assign(to, Proof::Proven);
            } else {
                nonsense.insert(to);
            }
        }
        return true;
    });
    // A slot behind the end of the table that it was read from is no entry: the index only
    // looked as if it could get there. With a carry the table starts a page before the slot.
    std::set<Loc> begins;
    for (const auto& [r, _] : s.rows) {
        if (r[2] == 0 || r[2] >= 0x8000) continue;
        const auto noted = s.starts.find(r);
        const uint16_t from = own_start != 0 || noted == s.starts.end() ? own_start : noted->second;
        const Loc at = slot(r);
        if (from == 0 || !table.contains(at)) continue;
        Loc start = loc(bank_of(at), from);
        const bool carried = at < start;
        if (carried) start -= 0x100;
        if (addr_of(start) < 0x100 || is_banked(start) != is_banked(at)) continue;
        if (at > table_end(start, high, id, !table_bank)) {
            behind = true;
            table.erase(at);
        } else if (!carried) {
            begins.insert(start);
        }
    }
    const size_t bad = nonsense.size();
    // Memory that is cleared before an address is stored there says nothing against
    // that address.
    const bool is_ret = jumps[id].kind == JumpKind::Ret;
    const size_t cleared = is_ret ? 0 : drop_half_cleared(out, nonsense);
    const size_t direct = out.size();
    const bool incomplete = s.truncated || !s.stuck.empty() || s.restless;
    bool unlimited = halves;
    for (const auto& [_, tos] : table) {
        for (const auto& t : tos) unlimited = unlimited || t.second;
    }
    // The address can also be a field of a record that the program finds by another address:
    // the routine that belongs to a scene or an enemy. Then the slots are no table that ends
    // somewhere, and nothing can be read between them. If all values are known and each of
    // them is code, there is nothing to sort out.
    const bool records = !incomplete && !s.base && std::all_of(table.begin(), table.end(), [&](const auto& row) {
        return std::all_of(row.second.begin(), row.second.end(), [&](const auto& t) { return plausible(t.first); });
    });
    if (records) {
        for (const auto& [_, tos] : table) {
            for (const auto& t : tos) out.insert_or_assign(t.first, Proof::Proven);
        }
        table.clear();
    }
    std::set<Loc> direct_targets;
    std::set<uint16_t> addresses;
    for (const auto& [t, _] : out) {
        direct_targets.insert(t);
        addresses.insert(addr_of(t));
    }
    for (const Loc t : nonsense) addresses.insert(addr_of(t));
    // If only the bank is unknown, a handful of banks that fit is still a useful
    // guess: most banks hold something else at that address.
    const bool few_banks = addresses.size() == 1 && direct <= 4;
    // When most of the values are nonsense, the rest is luck. Addresses a task
    // switcher takes from a stack are the exception.
    // Two out of three random addresses look like code, so in a long list even a
    // few that do not mean that it was not a list of addresses.
    const size_t tolerated = direct > 32 ? direct / 8 : direct / 2;
    // One address in many banks: at most one of them is right, so keep those that
    // are known to be code for another reason. In a long list, that is so for each address.
    // A short one can be all that a few callers hand over.
    bool other_banks = false;
    // If every path to here selects its bank itself, that is the right one, also where the main
    // program is at the same address in another. Else each far call would lead to all of it.
    bool selected = true;
    std::set<uint16_t> own, in_own;
    for (const uint16_t b : selected_banks(jumps[id].bank, false, false, &selected)) own.insert(rom->effective_bank(b));
    const auto others = selected ? banks_of_others(jumps[id], own) : std::map<uint16_t, std::set<uint16_t>>{};
    for (const auto& [t, _] : out) {
        if (selected && own.contains(static_cast<uint16_t>(bank_of(t)))) in_own.insert(addr_of(t));
    }
    other_banks = std::erase_if(out, [&](const auto& t) {
        const uint16_t bank = static_cast<uint16_t>(bank_of(t.first));
        const auto along = others.find(addr_of(t.first));
        if (is_banked(t.first) && along != others.end()) return !along->second.contains(bank);
        return is_banked(t.first) && in_own.contains(addr_of(t.first)) && !own.contains(bank);
    }) > 0;
    if (incomplete && direct > (addresses.size() == 1 ? 4u : 32u)) {
        const auto likely = selected_banks(jumps[id].bank);
        std::map<uint16_t, size_t> banks;
        for (const auto& [t, _] : out) banks[addr_of(t)]++;
        const size_t n = std::erase_if(out, [&](const auto& t) {
            const uint32_t* known = start_doubt.get(t.first);
            return banks[addr_of(t.first)] > 1 && !(known && *known < GUESS) && !contains(likely, static_cast<uint16_t>(bank_of(t.first)));
        });
        other_banks = other_banks || (n > 0 && addresses.size() > 1);
    }
    // An index that can be anything also leads between the jumps of such a row.
    const std::set<Loc> jump_row = table.empty() && overlap(out) ? row_of_jumps(out) : std::set<Loc>{};
    if (!jump_row.empty()) {
        std::erase_if(out, [&](const auto& t) { return !jump_row.contains(t.first); });
    } else if (bad - cleared > tolerated && !few_banks) {
        // Such a stack holds a few addresses, not hundreds of numbers.
        const bool stack = is_ret && bad <= 32;
        std::erase_if(out, [&](const auto& t) { return !stack || !stored_words.contains(addr_of(t.first)) || !starts_well(t.first); });
        // If it is only the bank that could be anything, one that the routine
        // selects itself on the way there is the best guess.
        if (out.empty() && addresses.size() == 1) {
            auto banks = selected_banks(jumps[id].bank);
            if (banks.empty()) banks = banks_before_calls(id);
            // Or the only one that was selected before this routine was called.
            if (banks.empty()) {
                banks = selected_banks(jumps[id].bank, true, true);
                if (banks.size() == 1) one_bank = rom->effective_bank(banks[0]);
                else banks.clear();
            }
            for (const uint16_t b : banks) {
                const Loc to = loc(rom->effective_bank(b), *addresses.begin());
                if (plausible(to)) out.emplace(to, Proof::Guess);
            }
            if (out.size() > 4) out.clear();
        }
    }
    if (!table.empty()) {
        const Loc first = table.begin()->first;
        const bool near = s.base && *s.base <= addr_of(first) && addr_of(first) - *s.base < 0x200;
        tables.insert_or_assign(id, near ? TableStart{loc(bank_of(first), *s.base), true} : TableStart{first, false});
    }
    const auto end_of = [&](Loc start) {
        const auto known = tables.find(id);
        const bool sure = begins.contains(start) || s.bases.contains(addr_of(start)) || (known != tables.end() && known->second.certain && known->second.at == start);
        return table_end(start, high, id, !table_bank, !sure);
    };
    // Entries are two bytes apart, or more if they also hold a bank.
    uint32_t stride = 0;
    if (s.stride >= 3) {
        stride = s.stride;
    } else {
        std::optional<Loc> prev;
        for (const auto& [at, _] : table) {
            if (prev && at - *prev < 0x200) stride = std::gcd(stride, at - *prev);
            prev = at;
        }
        if (stride < 3 || stride > 8) stride = 2;
    }
    // Whether the jump goes to what is in the table. It can also be only a part of
    // the address.
    size_t same = 0, different = 0;
    for (const auto& [r, _] : s.rows) {
        if (r[2] == 0 || r[2] >= 0x7FFF) continue;
        (entry(slot(r), high) == r[0] ? same : different)++;
    }
    // Not every index was found, but where the table starts is known. Read on
    // until its entries stop looking like code. This is for tables in ROM.
    bool read_on = false;
    if (stride == 2 && incomplete && same >= different) {
        const auto regs = one_bank ? one_bank : ar.as_const(jumps[id].bank);
        std::optional<Loc> start;
        if (!table.empty()) {
            start = tables.at(id).at;
        } else if (s.base && *s.base >= 0x150 && *s.base < 0x4000) {
            start = loc(0, *s.base);
        } else if (s.base && in_switchable(*s.base) && (table_bank || regs)) {
            start = loc(rom->effective_bank(table_bank ? *table_bank : *regs), *s.base);
        }
        const auto read_table = [&](Loc first) {
            const Loc end = end_of(first);
            for (Loc at = first; at <= end; at += 2) {
                const uint16_t addr = entry(at, high);
                Loc to;
                if (is_banked(at) && !table_bank) {
                    to = beside(at, addr);
                } else if (regs) {
                    to = loc(rom->effective_bank(*regs), addr);
                } else if (addr < 0x4000) {
                    to = loc(0, addr);
                } else {
                    continue;
                }
                auto& row = table[at];
                if (row.empty() && plausible(to)) {
                    row.emplace_back(to, true);
                    read_on = true;
                }
            }
        };
        if (start) {
            tables.insert_or_assign(id, TableStart{*start, s.base == addr_of(*start)});
            read_table(*start);
        }
        // Where paths meet before the jump, it can have several tables.
        for (const Loc first : begins) {
            if (first != start) read_table(first);
        }
        std::erase_if(table, [](const auto& row) { return row.second.empty(); });
    }
    if (stride > 2 && incomplete && same > different && fill_gaps(table, s, slot, stride, high)) read_on = true;
    // The same for a table that was copied to RAM.
    if (incomplete && s.base && *s.base >= 0x8000) {
        for (int n = 0; n < 0x100; n++) {
            const uint16_t at = static_cast<uint16_t>(*s.base + n * 2);
            const auto lo = likely_byte(at), hi = likely_byte(static_cast<uint16_t>(high ? at - 1 : at + 1));
            if (!lo || !hi) break;
            const Loc to = loc(0, static_cast<uint16_t>(*lo | *hi << 8));
            if (in_switchable(addr_of(to)) || !plausible(to)) {
                if (n == 0 || to == 0) continue;
                break;
            }
            out.emplace(to, Proof::Guess);
        }
    }
    unlimited = unlimited || read_on;
    bool cut = behind;
    // A slot within the table that holds no code, not only one behind its end.
    bool holes = false;
    // Records that one number selects are one table, however far the last ones are away.
    const bool one_table = stride > 2 && stride == s.stride && s.base && s.bases.size() <= 1;
    std::optional<std::pair<Loc, Loc>> limit;  // first and last usable slot
    size_t entries = 0;
    const Targets without_table = out;
    for (const auto& [at, tos] : table) {
        if (!limit || (at > limit->first + 0x200 && !one_table) || (at > limit->first && (s.bases.contains(addr_of(at)) || begins.contains(at)))) {
            const Loc known = tables.at(id).at;
            Loc start = begins.contains(at) ? at : !limit && at < known + 0x200 ? known : at;
            // If the index starts at 1, the program computes with an address in front of the
            // table. A row in which a routine starts is none.
            while (stride > 2 && routine_before(start, start + stride, id)) start += stride;
            limit = {start, stride == 2 ? end_of(start) : wide_table_end(start, stride, high, table, id)};
        }
        const auto [start, end] = *limit;
        if (at < start || at > end || (at - start) % stride != 0) {
            cut = true;
            continue;
        }
        bool code = false;
        for (const auto& [to, _] : tos) {
            if (plausible(to)) {
                out.emplace(to, Proof::Proven);
                code = true;
            } else {
                cut = holes = true;
            }
        }
        entries += code;
    }
    // If nothing says where a table starts and the address can be anything, the slots are all over
    // the ROM. When most of them are no entries, the rest is luck, as above.
    const bool anywhere = unlimited && incomplete && !s.base && s.bases.empty() && begins.empty() && entries * 2 < table.size();
    if (anywhere) out = without_table;
    // Instructions do not overlap, so targets that do were not all meant.
    const bool jumble = overlap(out);
    if (jumble) out.clear();
    // The same address in several banks means the bank was not really known.
    std::map<uint16_t, int> count;
    for (const auto& [t, _] : out) count[addr_of(t)]++;
    const bool unsure = std::any_of(count.begin(), count.end(), [](const auto& c) { return c.second > 1; });
    // If not all values are known, and the same slots were read in several banks, only one of them has
    // the table, and nothing says which. A bank where no slot leads to code has none. Without a start
    // it is no table: a field of a record in one bank says nothing about records in others. One that
    // starts in the first bank is there, even if slots behind its end are not.
    std::map<uint16_t, uint32_t> bank_of_slot;
    std::set<uint32_t> with_code;
    for (const auto& [at, tos] : table) {
        if (std::any_of(tos.begin(), tos.end(), [&](const auto& t) { return plausible(t.first); })) with_code.insert(bank_of(at));
    }
    const bool open = incomplete || (s.half_changed & AFTER_CALL) != 0;
    const bool several_tables = open && s.base.value_or(0) >= 0x4000 && std::any_of(table.begin(), table.end(), [&](const auto& row) {
        if (!with_code.contains(bank_of(row.first))) return false;
        const auto [known, fresh] = bank_of_slot.try_emplace(addr_of(row.first), bank_of(row.first));
        return !fresh && known->second != bank_of(row.first);
    });
    // A target is only proven if every computed value was a usable one.
    const bool guess = cut || unlimited || bad > 0 || s.assumed || other_banks;
    // Where a guess was wrong, the code is not code and the stack is not a stack,
    // so whatever is taken from it would lead to more of the same.
    const bool no_stack = jumps[id].switched || jumps[id].stack_in_rom;
    const bool baseless = no_stack && guess && !out.empty() && !certain.contains(jumps[id].scope);
    if (baseless) out.clear();
    const size_t before = out.size();
    std::erase_if(out, [&](auto& target) {
        auto& [t, proof] = target;
        // An address the program itself stored as a word is not a mix-up of
        // unrelated bytes.
        const bool stored = is_ret && direct_targets.contains(t) && stored_words.contains(addr_of(t));
        // What a loop leaves behind is right for one number of rounds, and nothing says for which.
        const auto rounds = by_rounds.find(t);
        const bool some_round = rounds != by_rounds.end() && rounds->second;
        if (one_bank || several_tables || count[addr_of(t)] > 1 || (((guess && direct > 0 && !stored) || some_round) && jump_row.empty())) {
            proof = Proof::Guess;
        } else if (guess || !jump_row.empty()) {
            proof = Proof::Likely;
        }
        return !opt.guess && proof == Proof::Guess;
    });
    const bool dropped = before > out.size();
    jumps[id].stored_by.clear();
    for (auto& [t, who] : stored_whole(jumps[id], direct_targets)) {
        Proof& proof = out.try_emplace(t, Proof::Guess).first->second;
        if (proof != Proof::Guess) continue;
        proof = Proof::Likely;
        jumps[id].stored_by.emplace(t, std::move(who));
    }
    for (const Loc t : given_targets(id)) out.insert_or_assign(t, Proof::Proven);
    if (const auto t = put_there(jumps[id])) out.insert_or_assign(*t, Proof::Proven);
    std::string why;
    const auto note = [&](const std::string& text) {
        if (!why.empty()) why += "; ";
        why += text;
    };
    if (s.assumed) note("assumes the interrupt arrives during a halt");
    if (one_bank && std::any_of(out.begin(), out.end(), [](const auto& t) { return is_banked(t.first); })) {
        note(std::format("assumes that bank ${:02X} is selected", *one_bank));
    }
    if (s.half_guessed) note("code that is only a guess stores half an address here");
    if (s.restless) note("what is stored here kept changing");
    uint8_t half_changed_by = s.half_changed;
    if (half_changed_by != 0) {
        // If everything that a single byte can make is there, no other value of it adds anything.
        // Which bank is selected only matters for addresses in one.
        const bool banked = std::any_of(s.rows.begin(), s.rows.end(), [](const auto& r) { return in_switchable(r.first[0]); });
        std::set<std::pair<uint16_t, uint16_t>> found;
        for (const auto& [r, _] : s.rows) found.emplace(r[0], banked ? r[1] : uint16_t{0});
        const std::array trees{jumps[id].dest, jumps[id].bank};
        const auto most = rows_of_a_byte(std::span(trees).first(banked ? 2 : 1));
        if (most && found.size() >= *most) half_changed_by = 0;
    }
    if ((half_changed_by & BY_INTERRUPT) != 0) {
        note(std::string(others_write.empty() ? "an interrupt" : "an interrupt or another task") +
             " can come between the two halves of this address, and what that mixes was left out");
    }
    if ((half_changed_by & BY_MANY_WAYS) != 0) note("what a handler stores there on different ways is too much to try, and was left out");
    if ((half_changed_by & BY_POINTER) != 0) note("a store through a pointer can change only one half of this address, and what that makes was left out");
    if ((half_changed_by & BY_GUESS) != 0) note("a handler that runs code which is only a guess can store something else there, and that was left out");
    if ((half_changed_by & BEFORE_CALL) != 0) note("a handler can have stored something else before a call with interrupts off, and that was left out");
    if ((half_changed_by & AFTER_CALL) != 0) note("it depends on a call that can also return in a way that was not found");
    if (other_banks) note("several banks are possible, and those that nothing else speaks for were left out");
    else if (unsure || several_tables) note("several banks are possible");
    if (!s.stuck.empty()) {
        std::string names;
        int n = 0;
        for (const E e : s.stuck) {
            if (n++ == 4) break;
            if (!names.empty()) names += ", ";
            names += show(e);
        }
        note("depends on " + names);
    }
    if (s.truncated) note("too many combinations to try them all");
    if (jump_row.empty() && std::any_of(by_rounds.begin(), by_rounds.end(), [&](const auto& x) { return x.second && out.contains(x.first); })) {
        note("a loop counts it up, and how often that goes around is not known");
    }
    if (anywhere) note(std::format("{} addresses it could be read from do not look like a table", table.size()));
    else if (unlimited) note("nothing limits the table index");
    if (dropped) note("guessing is turned off");
    if (!jump_row.empty()) note("goes into a row of jump instructions, so what lies between them was left out");
    if (bad > 0 && jump_row.empty()) note(std::format("{} computed targets do not look like code", bad));
    if (cut && !unlimited) note("some computed table entries are not code");
    if (jumble) note("the computed targets overlap");
    if (baseless) note("the code here was only reached through a guess");
    if (out.empty() && why.empty()) note("no value reaches it yet");
    const bool all = !incomplete && !one_bank && bad == 0 && !cut && !unlimited && !dropped && !jumble && !baseless && !unsure && !other_banks && jump_row.empty() &&
                     !s.half_guessed && half_changed_by == 0 && !s.assumed;
    const bool fits = !incomplete && !one_bank && bad == 0 && !cut && !dropped && !jumble && !baseless && !unsure && !out.empty();
    // Everything that a note above says speaks against it, except for the index.
    const bool only_index = !incomplete && !one_bank && unlimited && !halves && !anywhere && !holes && bad == 0 && !dropped && !jumble &&
                            !baseless && !unsure && !other_banks && jump_row.empty() && !s.half_guessed && half_changed_by == 0 &&
                            !s.assumed && !out.empty();
    return {std::move(out), !incomplete && !one_bank, all, fits, only_index, why.empty() ? std::nullopt : std::optional(std::move(why))};
}

}  // namespace gblanes
