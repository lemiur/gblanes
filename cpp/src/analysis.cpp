#include "analysis.hpp"

#include "values.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace gblanes {

namespace {

/// Walks after which a scope's entry values are forced to settle.
constexpr uint32_t RESTLESS = 16;
/// Results of calls that grow beyond this when the caller's values are filled in
/// are evaluated, and named after the call if that does not help.
constexpr uint16_t MAX_FILLED = 400;
/// The longest text or list to follow to its end.
constexpr int MAX_SCAN = 0x1000;
/// In how many callers to walk a routine that jumps where they say. All others
/// share the one copy that is walked by itself.
constexpr uint32_t MAX_COPIES = 32;
/// How many bytes below a return address count as the stack.
constexpr int STACK_ROOM = 32;
/// How many conditions of a path are kept. Dropping one is not wrong, but it is always the
/// oldest, and that is often the check of the index of a jump table.
constexpr size_t MAX_CONDS = 256;
/// Walks after which a scope is given up on.
constexpr uint32_t MAX_WALKS = 400;

/// Marks numbers of readings while it is not yet known what they will be called, and
/// those by the code that was executed itself, not by something it called.
constexpr uint32_t TEMPORARY = 0x8000'0000, OWN = 0x4000'0000;

void add_cond(Conds& conds, E e, bool v) {
    const auto at = std::lower_bound(conds.begin(), conds.end(), e, [](const auto& c, E x) { return c.first < x; });
    if (at != conds.end() && at->first == e) return;
    conds.insert(at, {e, v});
    if (conds.size() > MAX_CONDS) conds.erase(conds.begin());
}

Cause opposite(Cause c) { return std::pair(c->first, !c->second); }

}  // namespace

std::string name_of(Kind k) {
    switch (k.tag) {
        case Kind::Main: return "Main";
        case Kind::Routine: return "Routine";
        case Kind::Interrupt: return std::format("Interrupt({})", k.n);
        case Kind::Extra: return "Extra";
    }
    return "";
}

const char* name_of(EdgeKind k) {
    static constexpr const char* NAMES[] = {"Fall", "Taken", "Jump", "Indirect", "Call", "AfterCall", "Return"};
    return NAMES[static_cast<size_t>(k)];
}

const char* name_of(JumpKind k) {
    static constexpr const char* NAMES[] = {"Hl", "Ret", "BankedJump", "BankedCall", "Vector", "Code"};
    return NAMES[static_cast<size_t>(k)];
}

const char* name_of(Proof p) {
    static constexpr const char* NAMES[] = {"Proven", "Likely", "Guess", "Witnessed"};
    return NAMES[static_cast<size_t>(p)];
}

const char* name_of(LaneKind k) {
    static constexpr const char* NAMES[] = {"Start", "Branch", "Indirect", "Routine", "Interrupt"};
    return NAMES[static_cast<size_t>(k)];
}

/// State of one walk over a scope.
struct Analyzer::Walk {
    FuncId f;
    ScopeId sid;
    Ctx ctx;
    Loc at;
    bool dead;
    Conds conds;
    Log log;
    /// Words this scope itself has pushed and not popped yet.
    uint32_t pushed = 0;
    std::vector<Edge> edges;
    std::vector<SiteId> sites;
    std::vector<JumpId> jumps;
    End end;
    /// The scope turned out to contain a jump target and must be split.
    bool split = false;
    /// Something other than its edges is different from the last time.
    bool news = false;
    /// It is not certain which instruction the first one is.
    bool unsure = false;
    std::vector<Instr> instrs;
    std::vector<std::pair<size_t, State>> after_call;
    std::vector<std::pair<size_t, E>> computed;
    std::vector<Scope::Popped> popped{};
    /// A call that the instruction at `at` still has to make: a routine that it went to has
    /// returned to the start of the next one.
    struct Chained {
        State st;
        std::vector<Loc> to;
        E back;
        Cause cond;
    };
    std::vector<Chained> chain{};
    bool chaining = false;
    /// The routines it has entered like that, with the stack pointer the first and the last time.
    FxMap<Loc, std::pair<E, E>> entered{};
    /// How many times it has done so, and all the calls it has made.
    uint32_t chained = 0, linked = 0;
    std::optional<Returns> returns = std::nullopt;
    /// The edges of the scope from the last time. While it is walked, it has none itself.
    std::span<const Edge> before;
};

struct Analyzer::Stop {
    /// Stop at the first instruction outside this set, at the same call depth.
    const FxSet<Loc>* leaves = nullptr;
    /// Stop when the routine returns to this address. If neither is set, stop
    /// when it returns, wherever to.
    std::optional<E> returns;
    /// Stop when control comes here again, at the same call depth.
    std::optional<Loc> before = std::nullopt;
};

struct Analyzer::Ran {
    Loc from, to;
    State state;
    uint32_t iterations;
    /// Whether it stored anything besides numbers.
    bool stored_unknown = false;
};

/// Where the code at `$0100` jumps to: there is only room for a jump before the header.
std::optional<Loc> find_start(const Rom& rom) {
    constexpr Loc ENTRY = 0x100, HEADER = 0x104;
    for (Loc at = ENTRY; at < HEADER;) {
        const auto i = decode(at, [&](uint16_t k) { return std::optional(rom.byte(at + k)); });
        if (!i) break;
        const Flow flow = i->flow();
        if (flow.kind == Flow::Jump && !in_switchable(flow.to)) return flow.to;
        if (flow.kind != Flow::Next) break;
        at = i->next_addr();
    }
    return std::nullopt;
}

Analyzer::Analyzer(Rom image, Options options)
    : rom(std::make_shared<const Rom>(std::move(image))), opt(std::move(options)), ar(rom) {
    program_start = find_start(*rom);
    State init = State::at_reset(ar, opt.cgb);
    frames.push_back({0, 0, 0});
    add_func(0x0100, {Kind::Main}, std::move(init));
    for (const Loc e : opt.entries) f[func_at(e, std::nullopt)].kind = {Kind::Extra};
    if (rom->ram_banks > 1 || (rom->ram_banks == 1 && rom->has_clock())) leads.banks.cart = rom->ram_banks;
}

Origin Analyzer::origin(FuncId id) const {
    if (f[id].kind.tag == Kind::Main) return {};
    return {id};
}

Env Analyzer::env(FuncId id, ScopeId scope, Loc at, Log& log) {
    return {
        .ar = ar,
        .log = log,
        .origin = origin(id),
        .handlers = handlers,
        .pointers = pointers,
        .leads = leads,
        .scope = scope,
        .ime_on_entry = f[id].ime_on,
        .cgb = opt.cgb,
        .wram_bank = wram_bank,
        .at = at,
        .copy = scope == NOBODY ? 0 : sc[scope].ctx,
    };
}

// ----- Tables ---------------------------------------------------------------

/// Jumps to code that has turned out to be a routine since the last time can be calls.
bool Analyzer::find_tail_calls() {
    const auto known = std::exchange(routines_seen, static_cast<FuncId>(f.size()));
    if (known == routines_seen) return false;
    bool changed = false;
    for (const ScopeId s : live_scopes()) {
        const bool jumps_there = std::any_of(sc[s].succ.begin(), sc[s].succ.end(), [&](const Edge& e) {
            const FuncId* g = by_entry.get(sc[e.to].loc);
            return g && *g >= known && *g != sc[s].func && f[*g].kind.tag == Kind::Routine;
        });
        if (jumps_there) rewalk(s);
        changed |= jumps_there;
    }
    return changed;
}

FuncId Analyzer::add_func(Loc entry, Kind kind, State init) {
    const FuncId id = static_cast<FuncId>(f.size());
    if (is_banked(entry)) {
        init.set_bank(ar, bank_of(entry));
    } else if (rom->mbc == Mbc::None) {
        init.set_bank(ar, 1);
    }
    if (!rom->has_high_bank()) init.r[reg::BANK_HI] = ar.k(0);
    Func func{};
    func.entry = entry;
    func.kind = kind;
    func.init = std::move(init);
    f.push_back(std::move(func));
    const LaneId lane = static_cast<LaneId>(lanes.size());
    const LaneKind lane_kind = kind.tag == Kind::Main        ? LaneKind::Start
                               : kind.tag == Kind::Interrupt ? LaneKind::Interrupt
                                                             : LaneKind::Routine;
    lanes.push_back({lane_kind, entry, std::nullopt, std::nullopt});
    by_entry.get_or(entry, [&] { return id; });
    const ScopeId first = add_scope(id, 0, entry, lane);
    f[id].exit = add_scope(id, 0, EXIT, lane);
    enqueue(first);
    return id;
}

FuncId Analyzer::func_at(Loc entry, std::optional<Loc> from) {
    if (const FuncId* known = by_entry.get(entry)) return *known;
    State init = State::at_entry(ar, static_cast<uint32_t>(f.size()));
    const FuncId id = add_func(entry, {Kind::Routine}, std::move(init));
    lanes.back().from = from;
    return id;
}

ScopeId Analyzer::add_scope(FuncId func, Ctx ctx, Loc at, LaneId lane) {
    const ScopeId id = static_cast<ScopeId>(sc.size());
    Scope s{};
    s.func = func;
    s.ctx = ctx;
    s.loc = at;
    s.lane = lane;
    s.order = at == EXIT ? UINT64_MAX : 0;
    sc.push_back(std::move(s));
    f[func].starts.insert({ctx, at}, id);
    f[func].scopes.push_back(id);
    return id;
}

/// Schedule a scope to have its entry state recomputed.
void Analyzer::enqueue(ScopeId s) {
    Func& func = f[sc[s].func];
    func.work.emplace(sc[s].order, s);
    queue.emplace(func.rank, sc[s].func);
}

/// Schedule a scope to be walked again even if its entry state is the same.
void Analyzer::rewalk(ScopeId s) {
    sc[s].force = true;
    enqueue(s);
}

std::vector<const Edge*> Analyzer::arrivals(ScopeId s) const {
    std::vector<const Edge*> out;
    for (const ScopeId p : sc[s].parents) {
        for (const Edge& e : sc[p].succ) {
            if (e.to == s && (sc[s].dead || !e.dead)) out.push_back(&e);
        }
    }
    return out;
}

// ----- Main loop ------------------------------------------------------------

/// Order routines so that callees come before their callers, recursion aside.
/// Then most routines are final by the time a caller uses their results.
void Analyzer::rank_routines() {
    std::vector<std::vector<FuncId>> calls(f.size());
    for (const Site& s : sites) calls[s.func].insert(calls[s.func].end(), s.callees.begin(), s.callees.end());
    std::vector<bool> seen(f.size());
    uint32_t rank = 1;
    for (FuncId root = 0; root < f.size(); root++) {
        if (f[root].kind.tag == Kind::Routine || seen[root]) continue;
        seen[root] = true;
        std::vector<std::pair<FuncId, size_t>> stack{{root, 0}};
        while (!stack.empty()) {
            auto& [id, i] = stack.back();
            if (i < calls[id].size()) {
                const FuncId g = calls[id][i++];
                if (!seen[g]) {
                    seen[g] = true;
                    stack.emplace_back(g, 0);
                }
            } else {
                f[id].rank = rank++;
                stack.pop_back();
            }
        }
    }
    std::set<std::pair<uint32_t, FuncId>> reordered;
    for (const auto& [_, id] : queue) reordered.emplace(f[id].rank, id);
    queue = std::move(reordered);
    ranked = f.size();
}

bool Analyzer::out_of_time() {
    // Asking about the drive takes a while.
    if (!stopped && walks / 256 != checked_drive) {
        checked_drive = walks / 256;
        if (Scratch::nearly_full()) stopped = std::format("the drive with the scratch files is full in pass {}", passes);
    }
    if (!stopped && opt.time_limit && std::chrono::steady_clock::now() - started > *opt.time_limit) {
        stopped = std::format("the time limit of {} s was reached in pass {}", opt.time_limit->count(), passes);
    }
    return stopped.has_value();
}

/// Walk until nothing changes, or time runs out.
void Analyzer::settle() {
    rounds++;
    while (!out_of_time()) {
        if (f.size() > ranked + ranked / 16 + 4) rank_routines();
        if (queue.empty()) break;
        const FuncId id = queue.begin()->second;
        queue.erase(queue.begin());
        do {
            while (true) {
                if (f[id].scopes.size() > f[id].ordered + f[id].ordered / 8) sort_scopes(id);
                auto& work = f[id].work;
                if (work.empty()) break;
                const ScopeId s = work.begin()->second;
                work.erase(work.begin());
                process(s);
                if (out_of_time()) return;
            }
        } while (accelerate(id));
        publish(id);
    }
}

/// Number scopes so that each comes after the ones that lead to it, loops aside.
/// Loop bodies come before what follows the loop.
void Analyzer::sort_scopes(FuncId id) {
    const auto next = [&](ScopeId s) {
        std::vector<ScopeId> to;
        for (const Edge& e : sc[s].succ) to.push_back(e.to);
        std::stable_sort(to.begin(), to.end(), [&](ScopeId a, ScopeId b) { return sc[a].loc < sc[b].loc; });
        return to;
    };
    const ScopeId entry = f[id].first();
    std::vector<ScopeId> done;
    FxSet<ScopeId> seen;
    seen.insert(entry);
    std::vector<std::pair<ScopeId, std::vector<ScopeId>>> stack;
    stack.emplace_back(entry, next(entry));
    while (!stack.empty()) {
        auto& [s, to] = stack.back();
        if (to.empty()) {
            done.push_back(s);
            stack.pop_back();
            continue;
        }
        const ScopeId t = to.back();
        to.pop_back();
        if (seen.insert(t)) stack.emplace_back(t, next(t));
    }
    uint64_t n = 0;
    for (auto s = done.rbegin(); s != done.rend(); ++s) {
        n++;
        if (sc[*s].loc != EXIT) sc[*s].order = n << 16;
    }
    std::set<std::pair<uint64_t, ScopeId>> work;
    for (const auto& [_, s] : f[id].work) work.emplace(sc[s].order, s);
    f[id].work = std::move(work);
    f[id].ordered = f[id].scopes.size();
}

void Analyzer::process(ScopeId s) {
    const bool changed = merge_parents(s);
    const bool forced = std::exchange(sc[s].force, false);
    if (!sc[s].entry) {
        unwalk(s);
        return;
    }
    // What a shared `ret` finds on the stack can differ from one way to the next without a trace in
    // the state here.
    const auto other_returns = [&] {
        const auto& known = sc[s].returns;
        return known && shared_returns(s, known->popped.word, known->popped.sp, {}) != *known;
    };
    if (sc[s].loc == EXIT || (!changed && !forced && !other_returns())) return;
    if (sc[s].walks >= MAX_WALKS) {
        sc[s].end = {End::GaveUp};
        return;
    }
    sc[s].walks++;
    const uint64_t before = std::exchange(sc[s].changed_at, ++walks);
    if (!walk(s)) sc[s].changed_at = before;
    // Finish splitting scopes before anything else sees them.
    while (!redo.empty()) {
        const ScopeId x = redo.back();
        redo.pop_back();
        if (!sc[x].entry) continue;
        sc[x].changed_at = ++walks;
        walk(x);
    }
}

/// Drop everything a scope contributed.
void Analyzer::unwalk(ScopeId s) {
    sc[s].changed_at = ++walks;
    for (const Edge& e : std::exchange(sc[s].succ, {})) {
        std::erase(sc[e.to].parents, s);
        enqueue(e.to);
    }
    auto& owner = f[sc[s].func].owner;
    for (const Instr& i : std::exchange(sc[s].instrs, {})) {
        const Place at{sc[s].ctx, i.loc};
        const ScopeId* by = owner.get(at);
        if (by && *by == s) owner.erase(at);
    }
    for (const SiteId x : std::exchange(sc[s].sites, {})) drop_site(x, s);
    Scope& x = sc[s];
    x.after_call.clear();
    x.computed.clear();
    x.unsure = false;
    x.reads.clear();
    x.writes.clear();
    x.between = {};
    x.wild.clear();
    x.wild_values.clear();
    x.wild_reads.clear();
    x.pushed.clear();
    x.popped.clear();
    x.settled.clear();
    x.halts.clear();
    x.jumps.clear();
    x.touched.reset();
    x.stack = {};
    x.force = true;
}

void Analyzer::drop_site(SiteId site, ScopeId owner) {
    if (sites[site].scope != owner) return;
    for (const FuncId g : std::exchange(sites[site].callees, {})) {
        f[g].callers.erase(site);
        f[g].changed_at = walks;
    }
}

// ----- Merging --------------------------------------------------------------

/// Drop a cell at a symbolic address. What was stored there may be anywhere the
/// address can lead.
void Analyzer::lose(State& st, Key k) const {
    st.mem.erase(k);
    st.blurred.erase(k);
    if (const PMap* cells = leads.to.get(k & ~SYM)) st.blur(leads, *cells);
}

/// Marks cells that were found to differ while states are being merged.
constexpr Content DIFFERS{UINT32_MAX, 0};
/// Marks cells that nothing has written yet.
constexpr Content UNTOUCHED{UINT32_MAX, 1};

/// What two parents of scope `s` say about a block of cells, if that is the same
/// after all. A cell that is either `v` or its own symbol (unchanged around a
/// loop) is just `v`.
std::optional<Content> Analyzer::agree(FuncId func, ScopeId s, Key k, int size, PMap::Maybe x, PMap::Maybe y) {
    const Content own{static_cast<uint32_t>(Op::Phi), s};
    if (x == DIFFERS) return std::nullopt;
    if (x == own) return y.value_or(UNTOUCHED);
    if (y == own) return x.value_or(UNTOUCHED);
    if ((x && x->kind != 0) || (y && y->kind != 0)) {
        // At least one is a symbol of its own cell. Two of those never agree, and
        // neither does a run of them with a single tree.
        const PMap::Maybe& tree = x && x->kind == 0 ? x : y;
        if (size > 0 || !tree || tree->kind != 0) return std::nullopt;
        const Content other = *(x && x->kind == 0 ? y : x);
        if (content_of(ar, k, ar.eval(tree->id)) == other) return other;
        return std::nullopt;
    }
    if (x && y) {
        // Different trees can still have the same value.
        const E v = ar.eval(x->id);
        return v == ar.eval(y->id) ? std::optional(Content{0, v}) : std::nullopt;
    }
    if (size > 0) return std::nullopt;
    return ar.eval((x ? x : y)->id) == value(func, {}, k) ? std::optional(UNTOUCHED) : std::nullopt;
}

/// Merge the memory of several parents of scope `s`. Collects the blocks they
/// disagree about.
/// `lost` are cells at symbolic addresses that not all of them know.
PMap Analyzer::merge_cells(ScopeId s, std::vector<PMap> maps, std::vector<Block>& differ, std::vector<Key>& lost) {
    const FuncId func = sc[s].func;
    const Origin from = origin(func);
    State out;
    out.mem = std::move(maps[0]);
    std::vector<std::pair<Block, bool>> changes;  // and whether to erase it
    for (size_t i = 1; i < maps.size(); i++) {
        changes.clear();
        const auto settle = [&](Key k, int size, PMap::Maybe x, PMap::Maybe y) {
            // What is behind a pointer is only worth keeping if every parent
            // agrees on it; stack cells are tracked like any other.
            if (is_loose(ar, k)) {
                changes.push_back({{k, size, {}}, true});
                lost.push_back(k);
            } else if (const auto c = agree(func, s, k, size, x, y)) {
                changes.push_back({{k, size, *c}, false});
            } else if (x != DIFFERS) {
                changes.push_back({{k, size, DIFFERS}, false});
                differ.push_back({k, size, {static_cast<uint32_t>(Op::Phi), s}});
            }
        };
        out.mem.diff(maps[i], [&](Key k, int size, PMap::Maybe x, PMap::Maybe y) {
            // Power-up contents of the I/O registers differ from cell to cell, and
            // so do symbolic addresses.
            const bool special = is_sym(k) || (!from.routine && (!x || !y) && (k & 0xFFFF) >= 0xFF00);
            if (size == 0 || !special) return settle(k, size, x, y);
            for (Key n = 0; n < Key{1} << size; n++) settle(k + n, 0, x, y);
        });
        for (const auto& [b, gone] : changes) {
            if (gone || b.content == UNTOUCHED) {
                out.mem.erase(b.key, b.size);
            } else {
                out.set(ar, from, b.key, b.size, b.content);
            }
        }
    }
    for (const Block& b : differ) out.mem.put(b.key, b.size, b.content);
    return std::move(out.mem);
}

/// What the parents of scope `s` say about a register, unless they differ.
std::optional<E> Analyzer::merge_register(ScopeId s, const std::vector<Incoming>& states, Key r) {
    const E first = states[0].state->r[r];
    const auto same = [&](const Incoming& in) { return in.state->r[r] == first; };
    if (std::all_of(states.begin(), states.end(), same)) return first;
    const E own = ar.sym(Op::Phi, s, r, 0);
    std::optional<E> only;
    for (const Incoming& in : states) {
        const E v = ar.eval(in.state->r[r]);
        if (v == own) continue;
        if (only && *only != v) return std::nullopt;
        only = v;
    }
    return only;
}

/// Merge edge states. Disagreements become symbols of scope `s`. With `remember`
/// they are added to its symbol table, and what is there already stays a symbol.
std::pair<State, Conds> Analyzer::merge(ScopeId s, const std::vector<Incoming>& states, bool remember) {
    State st = *states[0].state;
    Conds conds = *states[0].conds;
    for (size_t i = 1; i < states.size(); i++) {
        std::erase_if(conds, [&](const auto& c) { return !contains(*states[i].conds, c); });
    }
    for (Key r = 0; r < NREG; r++) {
        std::optional<E> v;
        if (!remember || (sc[s].phi_regs >> r & 1) == 0) v = merge_register(s, states, r);
        st.r[r] = v ? *v : ar.sym(Op::Phi, s, r, 0);
        if (remember && !v) sc[s].phi_regs |= 1u << r;
    }
    std::vector<PMap> maps;
    for (const Incoming& in : states) {
        maps.push_back(in.state->mem);
        if (remember) maps.back().overlay(sc[s].phi_cells);
    }
    std::vector<Block> differ;
    std::vector<Key> lost;
    for (const Incoming& in : states) st.blurred.overlay(in.state->blurred);
    st.mem = merge_cells(s, std::move(maps), differ, lost);
    for (const Key k : lost) lose(st, k);
    if (remember) {
        for (const Block& b : differ) sc[s].phi_cells.put(b.key, b.size, b.content);
    }
    return {std::move(st), std::move(conds)};
}

/// Whether merging `edges` again gives what is there already: since the last time, only registers and
/// cells have changed that are symbols of scope `s` anyway. Where hundreds of calls return to the same
/// place, that is so nearly always, and merging all of them takes long.
bool Analyzer::merged_before(ScopeId s, const std::vector<Incoming>& edges, bool dead) {
    Scope& x = sc[s];
    // What else a merge depends on only changes between two rounds.
    if (!x.merged || !x.entry || x.merged->round != rounds || x.merged->dead != dead) return false;
    auto& ways = x.merged->ways;
    // The conditions are in the order of the first one.
    if (ways.size() != edges.size() || ways[0].from != edges[0].from) return false;
    const auto same = [&](const State& a, const State& b) {
        for (Key r = 0; r < NREG; r++) {
            if (a.r[r] != b.r[r] && (x.phi_regs >> r & 1) == 0) return false;
        }
        if (!(a.blurred == b.blurred)) return false;
        bool all = true;
        a.mem.diff(b.mem, [&](Key k, int size, auto, auto) {
            if (all) x.phi_cells.within(k, size, [&](Key, int, PMap::Maybe symbol) { all = all && symbol; });
        });
        return all;
    };
    // A parent that was walked again has moved to the end.
    std::vector<bool> used(ways.size());
    size_t at = 0;
    for (const Incoming& e : edges) {
        size_t tries = 0;
        while (tries < ways.size() && (used[at] || ways[at].from != e.from)) {
            at = (at + 1) % ways.size();
            tries++;
        }
        if (tries == ways.size() || ways[at].conds != *e.conds || !same(ways[at].state, *e.state)) return false;
        used[at] = true;
    }
    return true;
}

/// Recompute a scope's entry state. Returns whether it changed.
bool Analyzer::merge_parents(ScopeId s) {
    static const Conds NO_CONDS;
    const bool is_entry = at_entry(sc[s]);
    std::vector<Incoming> edges, dead;
    if (is_entry) edges.push_back({NOBODY, &f[sc[s].func].init, &NO_CONDS});
    for (const ScopeId p : sc[s].parents) {
        for (const Edge& e : sc[p].succ) {
            if (e.to == s) (e.dead ? dead : edges).push_back({p, &e.state, &e.conds});
        }
    }
    const bool all_dead = edges.empty();
    if (all_dead) edges = std::move(dead);
    if (edges.empty()) {
        const bool had = sc[s].entry.has_value();
        sc[s].entry.reset();
        return had;
    }
    if (sc[s].loop) try_fixed_loop(s, edges);
    if (merged_before(s, edges, all_dead)) return false;
    auto [st, conds] = merge(s, edges, true);
    Scope& x = sc[s];
    // Merging a few takes no longer than keeping them would.
    constexpr size_t MANY = 8;
    x.merged.reset();
    if (edges.size() >= MANY) {
        x.merged = std::make_unique<Merged>(Merged{{}, all_dead, rounds});
        for (const Incoming& e : edges) x.merged->ways.push_back({e.from, *e.state, *e.conds});
    }
    // Something keeps changing around a loop without the parents ever
    // disagreeing at the same time. A symbol for it settles the matter.
    if (x.walks > RESTLESS && x.entry) {
        const Content own{static_cast<uint32_t>(Op::Phi), s};
        for (Key r = 0; r < NREG; r++) {
            if (x.entry->r[r] == st.r[r]) continue;
            st.r[r] = ar.sym(Op::Phi, s, r, 0);
            x.phi_regs |= 1u << r;
        }
        std::vector<Block> moving;
        x.entry->mem.diff(st.mem, [&](Key k, int size, auto, auto) {
            if (!is_sym(k)) return moving.push_back({k, size, own});
            for (Key n = 0; n < Key{1} << size; n++) moving.push_back({k + n, 0, own});
        });
        for (const Block& b : moving) {
            if (is_loose(ar, b.key)) {
                lose(st, b.key);
                continue;
            }
            st.mem.put(b.key, b.size, own);
            x.phi_cells.put(b.key, b.size, own);
        }
    }
    // An address made from this scope's own symbols means something else each time
    // control comes here.
    std::vector<Key> renewed;
    st.mem.upper().each([&](Key k, int size, Content) {
        for (Key n = 0; n < Key{1} << size; n++) {
            if (!is_loose(ar, k + n)) continue;
            const auto syms = ar.symbols((k + n) & ~SYM);
            const bool own = std::any_of(syms.begin(), syms.end(), [&](E e) {
                const Node y = ar.node(e);
                return y.op == Op::Phi && y.a == s;
            });
            if (own) renewed.push_back(k + n);
        }
    });
    for (const Key k : renewed) lose(st, k);
    if (x.entry == st && x.conds == conds && x.dead == all_dead) return false;
    x.entry = std::move(st);
    x.conds = std::move(conds);
    x.dead = all_dead;
    return true;
}

// ----- Walking --------------------------------------------------------------

/// Whether code can be in this part of the RAM.
static bool holds_code(unsigned a) { return (a >= 0xA000 && a < 0xE000) || (a >= 0xFF80 && a < 0xFFFF); }

/// The RAM cell whose content `n` is, if it is nothing else.
static std::optional<uint16_t> content_of(const Node& n) {
    const bool symbol = n.op == Op::In || n.op == Op::Phi || n.op == Op::Out || n.op == Op::Vol;
    if (!symbol || !is_mem(n.b) || !holds_code(n.b & 0xFFFF)) return std::nullopt;
    return static_cast<uint16_t>(n.b);
}

/// The same for this cartridge. The RAM of an MBC2 only has half of each byte.
bool Analyzer::can_hold_code(unsigned a) const { return holds_code(a) && !rom->keeps_half(static_cast<uint16_t>(a)); }

/// The byte `n` of the instruction at `at` in RAM when control comes there in state `st`, if
/// that is certain: because of what the way there has stored, or because nothing else is ever
/// stored there.
std::optional<uint8_t> Analyzer::code_byte(const State& st, Loc at, uint16_t n, Trace* trace) const {
    const unsigned to = addr_of(at) + n;
    if (!can_hold_code(to)) return std::nullopt;
    const Version& version = versions[version_of(at)];
    if (version_of(at) != 0 && version.at == addr_of(at)) {
        if (n == 0) return version.first();
        if (version.last_at() == to) return version.last();
    }
    const uint16_t a = static_cast<uint16_t>(to);
    const Key k = cell_in(st, a);
    if (trace && !trace->written.contains(k) && trace->looked_at.insert(k)) {
        trace->found.insert(k, st.mem.get(k).value_or(NOTHING));
        if (st.blurred.contains(k)) trace->blurred.insert(k, {1, 0});
    }
    // A handler can store something there at any time, unless interrupts are off.
    const bool shared = handlers.write(leads.banks, k) != 0 && !ar.is(st.r[reg::IME], 0);
    if (const auto c = st.mem.get(k);
        c && c->kind == 0 && !shared && !st.is_blurred(leads, k) && !st.may_be_hit(ar, leads, k)) {
        if (const auto v = ar.number(c->id)) return static_cast<uint8_t>(*v);
    }
    const RamByte* known = stored_in(a);
    if (!known || known->more) return std::nullopt;
    const auto& numbers = known->numbers;
    // The first byte, and the second one after a prefix.
    const auto first = n == 0 ? std::nullopt : code_byte(st, at, 0);
    const bool opcode = n == 0 || first == 0xCB;
    // Another instruction, or another routine that is hooked in here with `jp` or `call`, is worth
    // following even if only guessed code stores it. That is no reason to doubt this one: see
    // `find_versions` and `put_there`. A branch inside of a routine, like the end of a loop, only
    // goes where certain code says.
    if (!known->guessed.empty() && (opcode || first == 0xC3 || first == 0xCD)) return std::nullopt;
    if ((known->zero || known->cleared) && !opcode) {
        return numbers.empty() && !known->cleared ? std::optional(uint8_t{0}) : std::nullopt;
    }
    return numbers.size() == 1 ? std::optional(numbers[0]) : std::nullopt;
}

/// The instruction at `at`, if it is certain what it is.
std::optional<Instr> Analyzer::fetch(const State& st, Loc at, Trace* trace) {
    const uint16_t addr = addr_of(at);
    return decode(at, [&](uint16_t n) -> std::optional<uint8_t> {
        if (addr >= 0x8000) return code_byte(st, at, n, trace);
        const unsigned a = addr + n;
        if (a >= 0x8000) return std::nullopt;
        return rom->byte(beside(at, static_cast<uint16_t>(a), st.bank(ar)));
    });
}

/// The code at `at` that starts with the instruction `op`, where there can be others. Nothing
/// if there is no number left for it.
std::optional<Loc> Analyzer::version(uint16_t at, uint16_t op) {
    // A location that says when something was read has no room for more.
    constexpr size_t MAX_NUMBER = 0x3FFF;
    const auto known = version_ids.find({at, op});
    if (known != version_ids.end()) return in_version(known->second, at);
    if (versions.size() > MAX_NUMBER) return std::nullopt;
    const uint16_t id = static_cast<uint16_t>(versions.size());
    versions.push_back({at, op});
    version_ids.emplace(std::pair(at, op), id);
    return in_version(id, at);
}

/// Where a jump from `at` to `addr` lands, unless that depends on an unknown
/// bank.
std::optional<Loc> Analyzer::land(Loc at, const State& st, uint16_t addr) const {
    if (addr >= 0x8000) {
        // Where a version starts, it can be another one the next time.
        const uint16_t version = version_of(at);
        return in_version(versions[version].at == addr ? uint16_t{0} : version, addr);
    }
    if (!in_switchable(addr)) return loc(0, addr);
    if (is_banked(at)) return loc(bank_of(at), addr);
    const auto b = st.bank(ar);
    if (!b) return std::nullopt;
    return loc(*b, addr);
}

/// Walk over a scope. Returns whether anything that others can see has changed.
bool Analyzer::walk(ScopeId sid) {
    const std::vector<Edge> old = std::exchange(sc[sid].succ, {});
    for (const Edge& e : old) std::erase(sc[e.to].parents, sid);
    const std::vector<SiteId> old_sites = std::exchange(sc[sid].sites, {});
    const FuncId id = sc[sid].func;
    const Loc start = sc[sid].loc;
    for (const Instr& i : std::exchange(sc[sid].instrs, {})) {
        const Place at{sc[sid].ctx, i.loc};
        const ScopeId* by = f[id].owner.get(at);
        if (by && *by == sid) f[id].owner.erase(at);
    }
    State st = start_of(sid);
    settled_by_calls.clear();
    Walk w{.f = id, .sid = sid, .ctx = sc[sid].ctx, .at = start, .dead = sc[sid].dead, .conds = sc[sid].conds, .before = old};
    w.unsure = starts_unsure(sid);
    while (true) {
        if (w.at != start || !w.instrs.empty()) {
            if (is_ours(w.f, w.ctx, w.at)) {
                edge(w, w.ctx, w.at, EdgeKind::Fall, std::move(st), std::nullopt);
                break;
            }
        }
        if (const uint16_t a = addr_of(w.at); a >= 0x8000) {
            // Executing a cell reads it, so its value has to be tracked.
            const uint8_t bank = static_cast<uint8_t>(cell_in(st, a) >> 16);
            for (int n = 0; n < 3; n++) w.log.reads.push_back(mem_key(bank, static_cast<uint16_t>(a + n)));
        }
        read_again(w);
        w.entered = {};
        w.chained = w.linked = 0;
        const auto i = fetch(st, w.at);
        if (i && is_other_version(w, st, i->cb ? static_cast<uint16_t>(0xCB00 | i->op) : i->op)) break;
        if (i && is_patched_jump(*i)) note_patched(w, st, *i);
        if (!(i ? step(w, st, *i) : walk_patched(w, st))) break;
    }
    for (const SiteId s : old_sites) {
        if (!contains(w.sites, s)) drop_site(s, sid);
    }
    use_fixed_loops(w);
    // A short loop that looks at memory again and again waits for an interrupt.
    const bool again = std::any_of(w.edges.begin(), w.edges.end(), [&](const Edge& e) { return e.to == sid; });
    if (again && w.instrs.size() <= 8 && w.log.writes.empty() && w.log.wild.empty()) {
        uint8_t who = 0;
        for (const Key k : w.log.reads) who |= handlers.write(leads.banks, k);
        for (Edge& e : w.edges) {
            if (who == 0) break;
            Log log;
            Env here = env(w.f, sid, w.at, log);
            e.state.after_interrupts(here, who & e.state.arriving(here));
        }
    }
    if (w.split) w.edges.clear();
    for (const Edge& e : w.edges) {
        auto& parents = sc[e.to].parents;
        if (!contains(parents, sid)) parents.push_back(sid);
    }
    // Wake up targets that see something new, and ones no longer reached.
    std::set<ScopeId> wake;
    for (const Edge& e : w.edges) {
        if (!contains(old, e)) wake.insert(e.to);
    }
    for (const Edge& e : old) {
        if (!contains(w.edges, e)) wake.insert(e.to);
    }
    Scope& x = sc[sid];
    x.succ = std::move(w.edges);
    x.instrs = std::move(w.instrs);
    x.after_call = std::move(w.after_call);
    x.computed = std::move(w.computed);
    x.unsure = w.unsure;
    x.reads = {};
    x.reads.insert_all(w.log.reads);
    x.writes = std::move(w.log.writes);
    x.between = std::move(w.log.between);
    x.wild = std::move(w.log.wild);
    x.wild_values = std::move(w.log.wild_values);
    x.pushed = std::move(w.log.pushed);
    x.popped = std::move(w.popped);
    x.settled = std::move(w.log.settled);
    x.settled.insert(x.settled.end(), settled_by_calls.begin(), settled_by_calls.end());
    x.wild_reads.clear();
    for (Loaded& l : w.log.loads) {
        const uint32_t when = ar.node(l.tree).c;
        x.wild_reads.emplace_back(ar.at_of(when), l.addr);
        auto& seen = memory_at[when];
        const auto mine = std::find_if(seen.begin(), seen.end(), [&](const Seen& y) { return y.scope == sid; });
        Seen now{sid, std::move(l.mem), std::move(l.blurred)};
        if (mine == seen.end()) {
            w.news = true;
            seen.push_back(std::move(now));
        } else {
            w.news = w.news || !(mine->mem == now.mem && mine->blurred == now.blurred);
            *mine = std::move(now);
        }
    }
    x.halts = std::move(w.log.halts);
    x.sites = std::move(w.sites);
    x.jumps = std::move(w.jumps);
    x.touched = w.log.touched_return;
    x.stack = w.log.stack;
    x.returns = std::move(w.returns);
    x.end = w.end;
    for (const ScopeId t : wake) enqueue(t);
    if (w.split) redo.push_back(sid);
    return w.news || w.split || old != x.succ || old_sites != x.sites;
}

/// The number of the computed jump at `w.at`, or of an instruction there that is not certain.
/// One instruction can be both.
JumpId Analyzer::note_jump(Walk& w, JumpKind kind, bool second) {
    constexpr uint32_t CODE = 0x1000;
    const auto step = static_cast<uint32_t>(std::count_if(w.jumps.begin(), w.jumps.end(), [&](JumpId x) {
        return jumps[x].loc == w.at && jumps[x].kind != JumpKind::Code;
    }));
    const JumpId id = jump_ids.get_or({{w.f, {w.ctx, w.at}}, kind == JumpKind::Code ? CODE + second : step}, [&] {
        Jump j{};
        j.func = w.f;
        j.loc = w.at;
        jumps.push_back(std::move(j));
        copies[w.at].push_back(static_cast<JumpId>(jumps.size() - 1));
        return static_cast<JumpId>(jumps.size() - 1);
    });
    jumps[id].kind = kind;
    jumps[id].second = second;
    jumps[id].scope = w.sid;
    return id;
}

/// Whether the version of the code that scope `s` starts with is only a guess.
bool Analyzer::starts_unsure(ScopeId s) const {
    const Loc start = sc[s].loc;
    if (version_of(start) == 0 || versions[version_of(start)].at != addr_of(start)) return false;
    return std::any_of(sc[s].parents.begin(), sc[s].parents.end(), [&](ScopeId p) {
        return std::any_of(sc[p].jumps.begin(), sc[p].jumps.end(), [&](JumpId id) {
            const auto to = jumps[id].targets.find(start);
            return jumps[id].kind == JumpKind::Code && to != jumps[id].targets.end() && to->second == Proof::Guess;
        });
    });
}

/// Which instruction is at `w.at` in RAM, where that is not certain. If it can only be one, the
/// walk goes on with it. If it can be several, the walk ends here, and each of them is a scope
/// of its own. The condition says what is in memory then, so that the bytes after it are from
/// the same version. With `second`, this is about the byte after the prefix `$CB`.
std::optional<uint8_t> Analyzer::opcode(Walk& w, State& st, bool second) {
    const uint16_t a = static_cast<uint16_t>(addr_of(w.at) + second);
    w.end = {End::NoCode};
    if (!can_hold_code(a)) return std::nullopt;
    const RamByte* known = stored_in(a);
    const auto only = known && known->numbers.size() == 1 ? std::optional(known->numbers[0]) : std::nullopt;
    // After something that is not certain, nothing is. So the best guess will do.
    if (w.unsure && only) return only;
    Env here = env(w.f, w.sid, w.at, w.log);
    const E addr = ar.k(a);
    const E byte = ar.eval(st.read8(here, addr));
    if (const auto v = ar.as_const(byte)) return static_cast<uint8_t>(*v);
    const JumpId id = note_jump(w, JumpKind::Code, second);
    Jump& j = jumps[id];
    j.dest = byte;
    j.bank = ar.k(0);
    j.conds = w.conds;
    if (!j.solved && only && opt.guess && !is_changing_data(addr_of(w.at))) {
        // Until it is worked out. Otherwise every instruction would take a pass.
        const auto op = static_cast<uint16_t>(second ? 0xCB00 | *only : *only);
        if (const auto to = version(addr_of(w.at), op)) j.targets = {{*to, Proof::Guess}};
    }
    if (j.targets.size() == 1) {
        const auto [to, proof] = *j.targets.begin();
        if (proof == Proof::Guess && !w.unsure) {
            if (!w.instrs.empty()) {
                // What is certain ends here.
                w.end = {End::Edges};
                edge(w, w.ctx, w.at, EdgeKind::Fall, std::move(st), std::nullopt);
                return std::nullopt;
            }
            w.unsure = true;
        }
        w.jumps.push_back(id);
        return versions[version_of(to)].last();
    }
    w.jumps.push_back(id);
    const Targets targets = j.targets;
    if (!targets.empty()) w.end = {End::Edges};
    for (const auto& [to, _] : targets) {
        const E op = ar.k(versions[version_of(to)].last());
        const E difference = ar.bin(Op::Sub, byte, op);
        const E same = ar.un(Op::IsZero, difference);
        edge(w, w.ctx, to, EdgeKind::Indirect, st, std::pair(same, true));
    }
    return std::nullopt;
}

/// Whether another instruction than `op` was found at `w.at` before. Then the walk goes on in
/// the version that starts with this one.
bool Analyzer::is_other_version(Walk& w, State& st, uint16_t op) {
    if (addr_of(w.at) < 0x8000 || first_found.get_or(w.at, [&] { return op; }) == op) return false;
    const auto to = version(addr_of(w.at), op);
    if (!to || *to == w.at) return false;
    w.end = {End::Edges};
    edge(w, w.ctx, *to, EdgeKind::Jump, std::move(st), std::nullopt);
    return true;
}

/// Whether something else than the address in it is ever stored in a jump or a call in RAM.
bool Analyzer::is_patched_jump(const Instr& i) const {
    if (i.addr() < 0x8000 || i.cb || i.len < 2 || i.flow().kind == Flow::Next) return false;
    for (uint16_t n = 1; n < i.len; n++) {
        const RamByte* x = stored_in(static_cast<uint16_t>(i.addr() + n));
        if (x && (x->more || x->numbers.size() > 1 || !x->guessed.empty() || x->cleared || (x->zero && !x->numbers.empty()))) return true;
    }
    return false;
}

/// The way to such a jump says where it leads this time. List it with the computed ones, so that
/// the targets of all copies are seen together.
void Analyzer::note_patched(Walk& w, const State& st, const Instr& i) {
    const uint16_t addr = i.flow().to;
    const auto to = land(w.at, st, addr);
    if (!to) return;
    const JumpId id = note_jump(w, JumpKind::Vector);
    Jump& j = jumps[id];
    j.dest = ar.k(addr);
    j.bank = ar.eval(st.bank_expr(ar));
    j.conds = w.conds;
    j.targets = {{*to, Proof::Proven}};
    j.latest = j.targets;
    j.withheld.clear();
    j.problem.reset();
    j.complete = true;
    w.jumps.push_back(id);
}

/// Go past an instruction in RAM of which not every byte is certain. Such code is often
/// patched: the opcode is known, but the operand is computed. Returns whether the walk goes
/// on at `w.at`.
bool Analyzer::walk_patched(Walk& w, State& st) {
    if (addr_of(w.at) < 0x8000) {
        w.end = {End::NoCode};
        return false;
    }
    auto op = code_byte(st, w.at, 0);
    if (!op) op = opcode(w, st);
    if (!op) return false;
    auto second = *op == 0xCB ? code_byte(st, w.at, 1) : std::nullopt;
    if (*op == 0xCB && !second) second = opcode(w, st, true);
    if (*op == 0xCB && !second) return false;
    if (is_other_version(w, st, static_cast<uint16_t>(second ? 0xCB00 | *second : *op))) return false;
    Instr i;
    i.loc = w.at;
    i.op = second.value_or(*op);
    i.cb = second.has_value();
    i.len = second ? uint8_t{2} : std::max<uint8_t>(length(*op), 1);
    bool known = true;
    for (uint16_t n = 1; !second && n < i.len; n++) {
        const auto x = code_byte(st, w.at, n);
        known = known && x;
        if (known) i.imm = static_cast<uint16_t>(i.imm | *x << (n == 1 ? 0 : 8));
    }
    if (known) {
        w.end = {End::Edges};
        if (is_patched_jump(i)) note_patched(w, st, i);
        return step(w, st, i);
    }
    i.imm = 0;
    E lo = ar.k(static_cast<uint16_t>(i.addr() + 1));
    E hi = ar.k(static_cast<uint16_t>(i.addr() + 2));
    Env here = env(w.f, w.sid, w.at, w.log);
    lo = st.read8(here, lo);
    hi = i.len == 3 ? st.read8(here, hi) : ar.k(0);
    const E operand = ar.make(Op::Concat, hi, lo);
    const Flow flow = i.flow();
    const Loc next = beside(w.at, i.next_addr());
    const size_t n = w.instrs.size();
    w.instrs.push_back(i);
    f[w.f].owner.insert({w.ctx, w.at}, w.sid);
    w.computed.emplace_back(n, operand);
    // Where it goes. The operand of `jr` is the distance.
    const auto target = [&] {
        if (i.len == 3) return operand;
        const E sign = ar.k(0x80);
        const E flipped = ar.make(Op::Xor, lo, sign);
        const E zero = ar.k(0);
        const E wide = ar.make(Op::Concat, zero, flipped);
        const E from = ar.k(static_cast<uint16_t>(addr_of(next) - 0x80));
        return ar.make(Op::Add16, wide, from);
    };
    const Cause cond = flow.conditional() ? Cause(st.condition(ar, flow.cond)) : std::nullopt;
    w.end = {End::Edges};
    switch (flow.kind) {
        case Flow::Next:
            here.operand = operand;
            st.exec(here, i);
            break;
        case Flow::Jump: transfer(w, st, target(), JumpKind::Vector, std::nullopt); return false;
        case Flow::JumpIf:
            transfer(w, st, target(), JumpKind::Vector, cond);
            edge(w, w.ctx, next, EdgeKind::Fall, std::move(st), opposite(cond));
            return false;
        case Flow::Call: {
            auto after = call_to(w, std::move(st), operand, next, std::nullopt, JumpKind::Vector);
            if (!after) return false;
            w.log.cut();
            enter_again(*after, w.f, w.ctx, next);
            if (returns_unsurely(w.sites, w.at)) {
                edge(w, w.ctx, next, EdgeKind::AfterCall, std::move(*after), std::nullopt);
                return false;
            }
            w.after_call.emplace_back(n, *after);
            st = std::move(*after);
            break;
        }
        case Flow::CallIf:
            if (auto after = call_to(w, st, operand, next, cond, JumpKind::Vector)) {
                edge(w, w.ctx, next, EdgeKind::AfterCall, std::move(*after), cond);
            }
            edge(w, w.ctx, next, EdgeKind::Fall, std::move(st), opposite(cond));
            return false;
        default: return false;
    }
    w.at = next;
    return true;
}

/// Whether a walk has come to unused space. The byte that fills it is `rst $38`, so it is none if there
/// is a routine. But if that is walked inside each caller, each of these bytes needs a copy of it, and
/// mostly a pass of its own. Nobody calls the same routine this many times in a row.
bool Analyzer::in_filler(Loc at) const {
    constexpr uint8_t RST_38 = 0xFF;
    constexpr uint16_t MANY = 8;
    if (addr_of(at) >= 0x8000 || rom->byte(at) != RST_38) return false;
    if (nothing_at_38) return true;
    const FuncId* g = by_entry.get(loc(0, 0x38));
    if (!g || !f[*g].inlined) return false;
    for (uint16_t n = 1; n < MANY; n++) {
        if (byte_near(at, n) != RST_38) return false;
    }
    return true;
}

/// Walk over one instruction. Returns whether the walk goes on at `w.at`.
bool Analyzer::step(Walk& w, State& st, const Instr& i) {
    const Flow flow = i.flow();
    w.instrs.push_back(i);
    f[w.f].owner.insert({w.ctx, w.at}, w.sid);
    const Loc next = beside(w.at, i.next_addr(), st.bank(ar));
    const Cause cond = flow.conditional() ? Cause(st.condition(ar, flow.cond)) : std::nullopt;
    switch (flow.kind) {
        case Flow::Illegal: w.end = {End::Illegal}; return false;
        case Flow::Next: {
            Env here = env(w.f, w.sid, w.at, w.log);
            st.exec(here, i);
            if (i.is_push()) w.pushed++;
            if (i.is_pop() && w.pushed > 0) w.pushed--;
            if (is_banked(w.at)) {
                const auto b = st.bank(ar);
                if (!b) {
                    // Whatever was selected, this code is still running.
                    st.set_bank(ar, bank_of(w.at));
                } else if (*b != bank_of(w.at)) {
                    go(w, std::move(st), loc(*b, i.next_addr()), EdgeKind::Jump, std::nullopt);
                    return false;
                }
            }
            w.at = next;
            return true;
        }
        case Flow::Jump: jump(w, std::move(st), flow.to, EdgeKind::Jump, std::nullopt); return false;
        case Flow::JumpIf:
            jump(w, st, flow.to, EdgeKind::Taken, cond);
            edge(w, w.ctx, next, EdgeKind::Fall, std::move(st), opposite(cond));
            return false;
        case Flow::Call: {
            if (in_filler(w.at)) {
                w.end = {End::Illegal};
                return false;
            }
            auto after = call(w, std::move(st), flow.to, next, std::nullopt);
            if (!after) return false;
            w.log.cut();
            enter_again(*after, w.f, w.ctx, next);
            if (returns_unsurely(w.sites, w.at)) {
                // What is certain ends here.
                w.end = {End::Edges};
                edge(w, w.ctx, next, EdgeKind::AfterCall, std::move(*after), std::nullopt);
                return false;
            }
            w.after_call.emplace_back(w.instrs.size() - 1, *after);
            st = std::move(*after);
            w.at = next;
            return true;
        }
        case Flow::CallIf:
            if (auto after = call(w, st, flow.to, next, cond)) {
                edge(w, w.ctx, next, EdgeKind::AfterCall, std::move(*after), cond);
            }
            edge(w, w.ctx, next, EdgeKind::Fall, std::move(st), opposite(cond));
            w.end = {End::Edges};
            return false;
        case Flow::Reti: st.r[reg::IME] = ar.k(1); [[fallthrough]];
        case Flow::Ret: ret(w, std::move(st), std::nullopt); return false;
        case Flow::RetIf:
            ret(w, st, cond);
            edge(w, w.ctx, next, EdgeKind::Fall, std::move(st), opposite(cond));
            // If it is not known where the `ret` leads, that is still so, although the scope goes on.
            if (w.end.tag != End::Unbalanced && w.end.tag != End::Unresolved) w.end.tag = End::Edges;
            return false;
        case Flow::JumpHl: {
            const E to = st.value(ar, 2);
            transfer(w, st, to, JumpKind::Hl, std::nullopt);
            return false;
        }
    }
    return false;
}

/// The scope starting at `at`, creating or splitting one if needed.
ScopeId Analyzer::scope_at(Walk& w, Ctx ctx, Loc at, EdgeKind kind, Cause cond) {
    if (const ScopeId* s = f[w.f].starts.get({ctx, at})) return *s;
    if (const ScopeId* by = f[w.f].owner.get({ctx, at})) {
        const ScopeId s = *by;
        if (s == w.sid) {
            w.split = true;
        } else {
            redo.push_back(s);
        }
        const ScopeId fresh = add_scope(w.f, ctx, at, sc[s].lane);
        sc[fresh].order = sc[s].order + 1;
        return fresh;
    }
    LaneId lane = sc[w.sid].lane;
    if (kind == EdgeKind::Taken || kind == EdgeKind::Indirect) {
        lane = static_cast<LaneId>(lanes.size());
        lanes.push_back({kind == EdgeKind::Taken ? LaneKind::Branch : LaneKind::Indirect, at, w.at, cond});
    }
    const ScopeId fresh = add_scope(w.f, ctx, at, lane);
    sc[fresh].order = sc[w.sid].order + 1;
    return fresh;
}

/// Record an edge out of the scope being walked. `cond` is what has to hold for
/// control to take it.
void Analyzer::edge(Walk& w, Ctx ctx, Loc to, EdgeKind kind, State st, Cause cond) {
    enter_again(st, w.f, ctx, to);
    const ScopeId target = to == EXIT ? f[w.f].exit : scope_at(w, ctx, to, kind, cond);
    auto [dead, conds] = under(w, cond);
    w.edges.push_back({target, kind, w.at, std::move(st), std::move(conds), dead});
}

/// Forget the conditions about what the instruction at `w.at` read the last time. In
/// a loop they are gone already, because paths meet where it starts, and each copy of a
/// routine that is walked inside its callers has names of its own. Only `Long` does not
/// say in which copy it was made.
void Analyzer::read_again(Walk& w) const {
    if (w.ctx == 0 || w.conds.empty()) return;
    std::erase_if(w.conds, [&](const auto& c) {
        const auto needs = ar.symbols(c.first);
        return std::any_of(needs.begin(), needs.end(), [&](E s) { return ar.node(s).op == Op::Long; });
    });
}

/// If control can come to `at` with another stack pointer as well, forget what does not hold
/// then. Nothing in this routine leads there, so no edge says so. Only the stack pointer is as
/// it was, or the routine could not go on.
void Analyzer::enter_again(State& st, FuncId func, Ctx ctx, Loc at) const {
    const Reentry* again = reentries.get(at);
    if (!again) return;
    const uint32_t when = ar.in_copy(at, ctx);
    bool other_ram = false;
    for (Key r = 0; r < NREG; r++) {
        if (r == reg::SP || (is_banked(at) && (r == reg::BANK_LO || r == reg::BANK_HI))) continue;
        const E v = ar.eval(st.r[r]);
        const Node n = ar.node(v);
        const bool known = n.op == Op::Vol && n.b == r && n.c == when;
        if (known || (again->fixed[r] && ar.as_const(v) == again->fixed[r])) continue;
        st.r[r] = ar.eval(ar.sym(Op::Vol, v, r, when));
        other_ram |= r == reg::RAM_BANK || r == reg::BANK_MODE;
    }
    if (other_ram) st.switch_bank(ar, leads, 0xA000, [](Key) {});
    if (opt.cgb && others_write.contains(mem_key(0, 0xFF70))) st.switch_bank(ar, leads, 0xD000, [](Key) {});
    st.blur(leads, others_write);
    // The routine has gone on in the meantime, so what is behind pointers and what it keeps on
    // the stack can be different, too. Only return addresses are still there.
    std::vector<Key> loose_cells, own;
    st.mem.upper().each([&](Key k, int size, Content) {
        for (Key n = 0; n < Key{1} << size; n++) (is_loose(ar, k + n) ? loose_cells : own).push_back(k + n);
    });
    for (const Key k : loose_cells) lose(st, k);
    const auto returns = [&](Key k) {
        const auto [base, off] = ar.base_offset(k & ~SYM);
        for (Ctx c = ctx; c != 0; c = frames[c].parent) {
            const E* slot = f[func].slots.get(c);
            if (!slot) continue;
            const auto [at_base, at_off] = ar.base_offset(*slot);
            if (base == at_base && static_cast<uint16_t>(off - at_off) < 2) return true;
        }
        const auto needs = ar.symbols(ar.eval(tree_of(ar, k, *st.mem.get(k))));
        return std::any_of(needs.begin(), needs.end(), [&](E e) {
            const Node n = ar.node(e);
            return n.op == Op::In && n.b == KEY_RET;
        });
    };
    for (const Key k : own) {
        if (!returns(k)) st.blurred.insert(k, {1, 0});
    }
}

/// Whether a condition is ruled out, and the conditions including it.
std::pair<bool, Conds> Analyzer::under(const Walk& w, Cause cond) const {
    if (!cond) return {w.dead, w.conds};
    const auto [e, v] = *cond;
    if (const auto known = ar.as_const(e)) return {w.dead || (*known == 1) != v, w.conds};
    std::pair<bool, Conds> out{w.dead, w.conds};
    if (!w.dead && !w.conds.empty()) {
        // It can contradict what is known without being the opposite of anything.
        Conds all{{e, v}};
        for (const auto& c : w.conds) {
            const auto needs = ar.symbols(c.first);
            // Such a symbol does not say when the cell was looked at.
            const bool vague = std::any_of(needs.begin(), needs.end(), [&](E s) {
                const Node n = ar.node(s);
                return n.op == Op::Vol && ar.at_of(n.c) == SOMEWHERE;
            });
            if (!vague) all.push_back(c);
        }
        out.first = contains(w.conds, std::pair(e, !v)) || !ar.possible(all);
    }
    // Code behind a contradiction is walked as if the last condition were not there.
    if (w.dead || !out.first) add_cond(out.second, e, v);
    return out;
}

/// Leave inlined routines whose return address has been popped.
Ctx Analyzer::leave_frames(const Walk& w, const State& st) const {
    Ctx ctx = w.ctx;
    while (ctx != 0) {
        const E* slot = f[w.f].slots.get(ctx);
        if (!slot) break;
        const auto [b1, o1] = ar.base_offset(st.r[reg::SP]);
        const auto [b2, o2] = ar.base_offset(*slot);
        if (b1 != b2 || static_cast<int16_t>(o1 - o2) <= 0) break;
        ctx = frames[ctx].parent;
    }
    return ctx;
}

/// The inlined call whose return address was where `v` was just popped from, if there is one.
/// The routine can have replaced it: by the address behind the data that follows the call, or
/// by one from a table there. Whatever it is, that is where it goes. But if the return address
/// was popped, `push af` can have saved the registers there. Only that puts flags on the stack.
std::optional<Loc> Analyzer::in_place_of_return(const Walk& w, const State& st, E v) {
    if (ar.node(ar.make(Op::Lo, v)).op == Op::PackF) return std::nullopt;
    const auto [base, off] = ar.base_offset(st.r[reg::SP]);
    for (Ctx ctx = w.ctx; ctx != 0; ctx = frames[ctx].parent) {
        const E* slot = f[w.f].slots.get(ctx);
        if (!slot) continue;
        const auto [at_base, at_off] = ar.base_offset(*slot);
        if (base == at_base && static_cast<uint16_t>(off - at_off) == 2) return frames[ctx].site;
    }
    return std::nullopt;
}

/// Whether `v` was just popped from where the return address of the routine itself was. So the
/// routine has written something else over it, like a far call that goes to an address which
/// its caller has left in RAM.
bool Analyzer::in_own_place(const Walk& w, const State& st, E v) {
    if (!origin(w.f).routine || ar.node(ar.make(Op::Lo, v)).op == Op::PackF) return false;
    const auto [base, off] = ar.base_offset(st.r[reg::SP]);
    return base == ar.sym(Op::In, w.f, reg::SP, 0) && off == 2;
}

/// Whether `to` is code this routine has walked already.
bool Analyzer::is_ours(FuncId func, Ctx ctx, Loc to) const {
    return f[func].starts.contains({ctx, to}) || f[func].owner.contains({ctx, to});
}

void Analyzer::jump(Walk& w, State st, uint16_t addr, EdgeKind kind, Cause cond) {
    if (const auto to = land(w.at, st, addr)) {
        go(w, std::move(st), *to, kind, cond);
    } else {
        transfer(w, st, ar.k(addr), JumpKind::BankedJump, cond);
    }
}

/// Jump to a known location: another scope of this routine, or a tail call.
void Analyzer::go(Walk& w, State st, Loc to, EdgeKind kind, Cause cond) {
    const Ctx ctx = leave_frames(w, st);
    if (is_banked(to)) st.set_bank(ar, bank_of(to));
    const bool ours = is_ours(w.f, ctx, to);
    if (!ours && w.f != MAIN && kind != EdgeKind::Indirect && sets_stack(to)) {
        start_over(w, st, {to}, cond);
        return;
    }
    if (is_routine(w, to)) {
        // This routine can have walked `to` before that turned out to be a routine. But only
        // a call leads back to an address that was pushed by hand.
        const auto back = return_address(w, st);
        if (back && (!ours || by_hand(w, st, *back))) {
            if (!comes_back(w, st, to)) {
                tail_call(w, st, {to}, *back, cond);
                return;
            }
            return_by_hand(w.f, &Func::returns_anywhere);
        }
    }
    edge(w, ctx, to, kind, std::move(st), cond);
}

/// Whether another routine that is not walked inside its callers starts at `to`.
bool Analyzer::is_routine(const Walk& w, Loc to) const {
    const FuncId* known = by_entry.get(to);
    return known && *known != w.f && !f[*known].inlined;
}

/// Whether the return address `back` was put on the stack without a call.
bool Analyzer::by_hand(const Walk& w, const State& st, E back) {
    const auto a = ar.as_const(back);
    const auto to = a ? land(w.at, st, *a) : std::nullopt;
    return to && !follows_call(w, *to) && !follows_dispatch(w.f, w.ctx, *to);
}

/// Go on at `to` without ever coming back, leaving all callers behind: a soft
/// reset, or a return to the main loop from deep inside. What runs there is a
/// routine of its own, since it starts with other values than the first time.
void Analyzer::start_over(Walk& w, const State& st, const std::vector<Loc>& to, Cause cond) {
    std::vector<FuncId> routines;
    for (const Loc t : to) routines.push_back(func_at(t, w.at));
    link_site(w, st, routines, cond);
    w.end = {End::Restart, to[0]};
}

/// Whether the code at `to` points the stack somewhere new before using it.
/// Jumping there from a routine abandons the call stack: it is a soft reset, not
/// part of the routine. The same goes for the start of the program, whatever it does before
/// it loads the stack pointer: the boot ROM leaves nothing there to return to.
bool Analyzer::sets_stack(Loc to) {
    if (to == program_start) return true;
    if (const bool* known = stack_setups.get(to)) return *known;
    const auto search = [&] {
        Loc at = to;
        for (int n = 0; n < 64 && addr_of(at) < 0x8000; n++) {
            const auto i = decode(at, [&](uint16_t k) -> std::optional<uint8_t> {
                const unsigned a = addr_of(at) + k;
                if (a >= 0x8000) return std::nullopt;
                return rom->byte(beside(at, static_cast<uint16_t>(a)));
            });
            if (!i) return false;
            const Flow flow = i->flow();
            switch (flow.kind) {
                case Flow::Jump:
                    if (in_switchable(flow.to) && !is_banked(at)) return false;
                    at = loc(bank_of(at), flow.to);
                    break;
                case Flow::Next: case Flow::JumpIf: at = beside(at, i->next_addr()); break;
                // The others end the search or use the old stack.
                default: return false;
            }
            if (!i->cb && i->op == 0x31) return true;
            if (i->is_push() || i->is_pop()) return false;
        }
        return false;
    };
    const bool found = search();
    stack_setups.insert(to, found);
    return found;
}

/// The word on top of the stack, if it looks like a return address.
std::optional<E> Analyzer::return_address(const Walk& w, const State& st) {
    Log log;
    Env here = env(w.f, w.sid, w.at, log);
    const E top = ar.eval(st.top(here));
    const Node n = ar.node(top);
    // Few routines are below the header, and small numbers are common.
    const bool ok = n.op == Op::Const ? (n.a >= 0x100 && n.a < 0x8000) || n.a >= 0xFF80 || (n.a < 0x100 && plausible(n.a))
                                      : n.op == Op::In && n.a == w.f && n.b == KEY_RET;
    return ok ? std::optional(top) : std::nullopt;
}

/// Whether the instruction at `w.at` has entered the routine at `to` before and has not got any
/// further up the stack since then. That is no row of calls but a loop, and nothing says how
/// often it goes around: the routine keeps its own address on the stack.
bool Analyzer::comes_back(const Walk& w, const State& st, Loc to) const {
    // As many words as there are at most. Whoever takes more has gone back somewhere.
    constexpr uint32_t MAX_CHAINED = 0x8000;
    const auto* before = w.entered.get(to);
    if (!before) return false;
    const auto [base, off] = ar.base_offset(st.r[reg::SP]);
    const auto [old_base, first] = ar.base_offset(before->first);
    const auto last = ar.base_offset(before->second).second;
    return base != old_base || static_cast<uint16_t>(off - first) <= static_cast<uint16_t>(last - first) ||
           w.chained >= MAX_CHAINED;
}

/// Routine `id` goes through others that return to each other, and is walked as one loop with
/// them. So what a `ret` finds there can be an address although no caller has left it.
void Analyzer::return_by_hand(FuncId id, bool Func::*how) {
    if (std::exchange(f[id].*how, true)) return;
    for (const ScopeId s : f[id].scopes) {
        const End& end = sc[s].end;
        if (end.tag == End::Unbalanced || end.tag == End::Unresolved || end.partly) rewalk(s);
    }
}

/// Call the routines at `to`, and go on at `back`, which is on top of the stack. That can be the
/// next routine, and so on: thousands of them if the whole stack was filled by hand. So they
/// take turns here instead of calling this function from inside itself.
void Analyzer::tail_call(Walk& w, const State& st, const std::vector<Loc>& to, E back, Cause cond) {
    w.chain.push_back({st, to, back, cond});
    if (std::exchange(w.chaining, true)) return;
    while (!w.chain.empty() && !out_of_time()) {
        auto [in, routines, next, cause] = std::move(w.chain.back());
        w.chain.pop_back();
        // It can be a routine and also the place that a call returns to.
        const Ctx ctx = leave_frames(w, in);
        for (const Loc t : routines) {
            enter_again(in, w.f, ctx, t);
            const E sp = in.r[reg::SP];
            w.entered.get_or(t, [&] { return std::pair(sp, sp); }).second = sp;
        }
        w.chained++;
        const auto waiting = static_cast<ptrdiff_t>(w.chain.size());
        if (auto after = enter(w, in, routines, Back{std::nullopt, next}, cause)) {
            arrive(w, std::move(*after), next, cause, true);
        }
        std::reverse(w.chain.begin() + waiting, w.chain.end());
    }
    w.chain.clear();
    w.chaining = false;
}

/// What the word `v` is that a `ret` has just popped. Every return is decided here, in this
/// order: what is certain comes first, and a register that was saved is what is left.
/// `trusted` means a routine was already entered with `v` as its return address.
Arrival Analyzer::judge(const Walk& w, const State& st, E v, bool trusted) {
    const Node n = ar.node(v);
    if (n.op == Op::In && n.a == w.f && n.b == KEY_RET) return {Arrival::Own, {}};
    const auto known = ar.as_const(v);
    // Only what was not pushed in this scope can have been there before.
    const auto call = w.pushed == 0 ? in_place_of_return(w, st, v) : std::nullopt;
    std::optional<Loc> to;
    if (known) {
        // Returning into switchable code: it must be the code that called.
        const uint16_t a = *known;
        for (Ctx ctx = w.ctx; ctx != 0 && !to; ctx = frames[ctx].parent) {
            const Loc site = frames[ctx].site;
            const bool near = static_cast<uint16_t>(addr_of(site) + 3 - a) <= 2;
            if (near && is_banked(site)) to = loc(bank_of(site), a);
            if (near && version_of(site) != 0) to = in_version(version_of(site), a);
        }
        if (!to) to = land(w.at, st, a);
        // The bank can have come from the caller, and is not known here then. It is the one of the
        // code that put the address there: with the call, or what pushed it by hand.
        if (!to && in_switchable(a) && (call || trusted)) {
            const Loc from = call ? *call : w.ctx != 0 ? frames[w.ctx].site : f[w.f].entry;
            if (is_banked(from)) to = loc(bank_of(from), a);
        }
        if (!to) {
            // Or the routine has moved its return address to another place on the stack. Calls of
            // this routine show where it is.
            const std::set<Loc> after = after_own_calls(w, a);
            if (!after.empty()) return {Arrival::Address, {after.begin(), after.end()}};
        }
        // What is behind data need not look like code: more data can follow after a call.
        const bool behind_data = to && call && !rejected.contains(*to);
        if (to && (trusted || behind_data || follows_call(w, *to) || follows_dispatch(w.f, w.ctx, *to))) {
            return {Arrival::Address, {*to}};
        }
        // `push hl; reti` is how an interrupt handler jumps to a soft reset. What was not pushed
        // just now can also be a number that was saved. Empty space and the header lead to the
        // start of the program, too, but only where that begins a scope is a place to start over.
        if (to && w.f != MAIN && sets_stack(*to) && (w.pushed != 0 || f[MAIN].starts.contains({0, *to}))) return {Arrival::Reset, {*to}};
    }
    // With the stack pointer itself loaded from memory, anything goes.
    const auto base = ar.base_offset(st.r[reg::SP]).first;
    const bool switched = base && !ar.is_stack_addr(*base);
    // Nobody saves a register where it is lost. In a loop the stack pointer can have several values.
    const auto sp = ar.as_const(st.r[reg::SP]);
    const bool in_rom = f[w.f].stack_in_rom && base != ar.sym(Op::In, w.f, reg::SP, 0);
    const bool can_save = sp ? keeps_word(static_cast<uint16_t>(*sp - 2)) : !in_rom;
    const bool by_hand = w.pushed != 0 || !can_save || f[w.f].returns_anywhere;
    if (by_hand || call || (!known && (trusted || switched))) return {Arrival::Computed, {}};
    if (in_own_place(w, st, v)) return {Arrival::Replaced, {}};
    if (to && starts_code(w.f, w.ctx, *to)) return {Arrival::Computed, {*to}};
    if (to) return {Arrival::Saved, {*to}};
    return {Arrival::Saved, {}};
}

/// Go on where a `ret` leads that has just popped `v`.
void Analyzer::arrive(Walk& w, State st, E v, Cause cond, bool trusted) {
    const Arrival x = judge(w, st, v, trusted);
    if (follow(w, st, x, cond)) return;
    const auto base = ar.base_offset(st.r[reg::SP]).first;
    Paths paths;
    if (!ar.as_const(v) && !trusted && !(base && !ar.is_stack_addr(*base))) paths = follow_paths(w, st, v, cond);
    switch (x.kind) {
        case Arrival::Computed:
            if (paths.found && !paths.others) return;
            transfer(w, st, v, JumpKind::Ret, cond);
            break;
        case Arrival::Replaced:
            // That only makes sense together with what the caller has put there.
            if (paths.found && !paths.others) return;
            w.log.touched_return = w.at;
            w.end = {End::Unresolved};
            break;
        default:
            // The others are mostly registers that were saved.
            if (paths.found) break;
            w.end = {paths.all ? End::Unbalanced : End::Unresolved, 0, v};
            for (const Loc to : x.to) odd_returns[to].scopes.insert(w.sid);
            return;
    }
    if (!paths.found) return;
    if (w.end.tag == End::Unresolved) w.end = {};
    w.end.partly = paths.odd;
}

/// Do what `judge` says, if that settles it.
bool Analyzer::follow(Walk& w, const State& st, const Arrival& x, Cause cond) {
    switch (x.kind) {
        case Arrival::Own: edge(w, 0, EXIT, EdgeKind::Return, st, cond); return true;
        case Arrival::Address:
            for (const Loc to : x.to) go(w, st, to, EdgeKind::Jump, cond);
            return true;
        case Arrival::Reset: start_over(w, st, x.to, cond); return true;
        default: return false;
    }
}

/// Routines often share their last instructions. Then what was popped as `v` depends on where
/// control came from, and this returns to one place or the other. Judge each of them.
Analyzer::Paths Analyzer::follow_paths(Walk& w, const State& st, E v, Cause cond) {
    const E sp = st.r[reg::SP];
    w.returns = shared_returns(w.sid, v, sp, w.before);
    const bool others = w.returns->others;
    Paths out{false, others, others || w.returns->flags, all_returns_known(*w.returns, w.f)};
    for (const Popped& p : w.returns->ways) {
        if (!is_depth_known(p, sp, w.f)) continue;
        State there = st;
        there.r[reg::SP] = p.sp;
        const Arrival x = judge(w, there, p.word, false);
        if (follow(w, there, x, cond)) {
            out.found = true;
        } else if (x.kind == Arrival::Computed && !x.to.empty()) {
            transfer(w, there, p.word, JumpKind::Ret, cond);
            out.found = true;
        } else if (x.kind == Arrival::Saved) {
            out.odd = true;
            for (const Loc to : x.to) odd_returns[to].scopes.insert(w.sid);
        } else {
            out.others = out.odd = true;
        }
    }
    return out;
}

/// Whether it is clear how much is on the stack after `x` was popped. If not, control could end
/// up in the wrong copy of a routine, and with less on the stack every round. `sp` is the stack
/// pointer that all paths share: if that has not been replaced, they do not differ in it.
bool Analyzer::is_depth_known(const Popped& x, E sp, FuncId func) const {
    const auto base = ar.base_offset(x.sp).first;
    return x.sp == sp || !base || *base == ar.sym(Op::In, func, reg::SP, 0);
}

/// Whether every place was found and could be followed that a shared `ret` leads to.
bool Analyzer::all_returns_known(const Returns& x, FuncId func) const {
    return x.complete && std::all_of(x.ways.begin(), x.ways.end(), [&](const Popped& p) { return is_depth_known(p, x.popped.sp, func); });
}

/// The words that `v`, which was on the stack, can stand for if paths have met since they
/// were put there, each with what the stack pointer `sp` is then: numbers, and the return
/// address of the routine. `others` says whether there is anything else besides flags, which
/// only `push af` puts there. If it takes too long, it finds nothing and is not `complete`.
///
/// What a `ret` finds can depend on where the same `ret` has led before: a routine that pushes its
/// own address twice comes back to itself twice. So while a scope is walked, `own` has to be the
/// edges that it had the last time. Without them the answer would never be the same as after the walk.
Returns Analyzer::popped_words(E v, E sp, std::span<const Edge> own) const {
    // A loop that pushes something every round would never end.
    constexpr size_t MAX_SEEN = 10000, MAX_WORDS = 500;
    Returns all{{v, sp}, {}, true};
    std::vector<Popped> todo{{v, sp}};
    std::set<Popped> seen;
    const auto other = [&](E low) { (ar.node(low).op == Op::PackF ? all.flags : all.others) = true; };
    while (!todo.empty()) {
        const Popped now = todo.back();
        todo.pop_back();
        if (!seen.insert(now).second) continue;
        // What was seen until then depends on the order, so none of it counts.
        if (seen.size() > MAX_SEEN || all.ways.size() > MAX_WORDS) return {{v, sp}, {}, false, true, true};
        const Node n = ar.node(now.word);
        if (n.op == Op::Const || (n.op == Op::In && n.b == KEY_RET)) {
            all.ways.push_back(now);
            continue;
        }
        if (n.op != Op::Concat) {
            all.others = true;
            continue;
        }
        const std::array<E, 2> halves{n.b, n.a};
        const std::array<Node, 2> nodes{ar.node(n.b), ar.node(n.a)};
        // The cells themselves, where the return address was at the start.
        const auto is_own = [&](size_t i) {
            const Node& x = nodes[i];
            if (x.op != Op::In || !is_sym(x.b)) return false;
            const auto [base, off] = ar.base_offset(static_cast<E>(x.b & ~SYM));
            return base == ar.sym(Op::In, x.a, reg::SP, 0) && off == i;
        };
        if (is_own(0) && is_own(1)) {
            all.ways.push_back({ar.sym(Op::In, nodes[0].a, KEY_RET, 0), now.sp});
            continue;
        }
        const auto put = [&](const std::array<E, 2>& x, E then) {
            const E word = ar.eval(ar.bin(Op::Concat, x[1], x[0]));
            todo.push_back({word, then});
        };
        // A store through a pointer hardly ever means the stack.
        if (nodes[0].op == Op::Vol || nodes[1].op == Op::Vol) {
            std::array<E, 2> known = halves;
            for (size_t i = 0; i < 2; i++) {
                if (nodes[i].op == Op::Vol) known[i] = nodes[i].a;
            }
            put(known, now.sp);
            continue;
        }
        // Go back over the place where paths have met last. They can differ in what is on the
        // stack, or in how much.
        const auto pointer = [&](E e) -> std::optional<std::pair<ScopeId, uint16_t>> {
            const auto [from, off] = ar.base_offset(e);
            const Node x = from ? ar.node(*from) : Node{};
            if (!from || x.op != Op::Phi || x.b != reg::SP || x.c != 0) return std::nullopt;
            return std::pair(static_cast<ScopeId>(x.a), off);
        };
        std::optional<ScopeId> met;
        const auto later = [&](ScopeId s) {
            if (!met || sc[*met].order < sc[s].order) met = s;
        };
        for (const Node& x : nodes) {
            if (x.op == Op::Phi && x.c == 0) later(x.a);
            if (x.op != Op::Load) continue;
            if (const auto at = pointer(x.a)) later(at->first);
        }
        if (!met) {
            other(halves[0]);
            continue;
        }
        const Scope& at = sc[*met];
        const auto before = [&](const State& st) {
            const auto moved = [&](E e) {
                const auto by = pointer(e);
                if (!by || by->first != *met) return e;
                const E off = ar.k(by->second);
                return ar.eval(ar.bin(Op::Add16, st.r[reg::SP], off));
            };
            const auto cell = [&](Key k) { return ar.eval(st.get(ar, origin(at.func), opt.cgb, leads, k)); };
            std::array<E, 2> then = halves;
            for (size_t i = 0; i < 2; i++) {
                const Node& x = nodes[i];
                if (x.op == Op::Phi && x.a == *met) {
                    then[i] = cell(x.b);
                } else if (x.op == Op::Load && pointer(x.a)) {
                    const E addr = moved(x.a);
                    if (addr == x.a) continue;
                    const auto a = ar.as_const(addr);
                    if (a && *a < 0x8000) return;
                    then[i] = cell(a ? plain_cell(*a) : SYM | addr);
                }
            }
            put(then, moved(now.sp));
        };
        for (const Edge* x : arrivals(*met)) before(x->state);
        for (const Edge& x : own) {
            if (x.to == *met && (at.dead || !x.dead)) before(x.state);
        }
        if (at_entry(at)) before(f[at.func].init);
    }
    std::sort(all.ways.begin(), all.ways.end());
    return all;
}

/// What `popped_words` finds for the end of scope `s`. If there are too many paths now, the places
/// stay that were found before. Without them the `ret` would lead nowhere, and if it is what makes
/// the paths so many, all would begin again.
Returns Analyzer::shared_returns(ScopeId s, E v, E sp, std::span<const Edge> own) const {
    Returns now = popped_words(v, sp, own);
    if (!now.complete && sc[s].returns) now.ways = sc[s].returns->ways;
    return now;
}

/// Look again where returns lead that depend on the path. New paths may have come since the
/// scope was walked. Returns whether there is something new.
bool Analyzer::find_shared_returns() {
    bool changed = false;
    for (const ScopeId s : live_scopes()) {
        Scope& x = sc[s];
        // After too many walks it stays as it is, and the listing says so.
        if (!x.returns || x.walks >= MAX_WALKS) continue;
        const Popped popped = x.returns->popped;
        if (shared_returns(s, popped.word, popped.sp, {}) == *x.returns) continue;
        rewalk(s);
        changed = true;
    }
    return changed;
}

/// The byte of code `back` bytes before `at`, if it is known.
std::optional<uint8_t> Analyzer::byte_before(Loc at, uint16_t back) const {
    if (addr_of(at) < back) return std::nullopt;
    const uint16_t a = static_cast<uint16_t>(addr_of(at) - back);
    if (a < 0x8000) return rom->byte(loc(bank_of(at), a));
    return likely_byte(a);
}

/// Whether the instruction before `at` is a call, so that `at` is where that
/// call returns to rather than an address pushed by hand. If the code there was never
/// walked, only its bytes tell, and those can be the operand of something else.
bool Analyzer::follows_call(Loc at) const {
    if (const bool* call = calls_before.get(at)) return *call;
    // The logo in the header has bytes that would be calls.
    const auto before = [&](uint16_t back) {
        const int a = addr_of(at) - back;
        return a >= 0x104 && a < 0x150 ? uint8_t{0} : byte_before(at, back).value_or(0);
    };
    const uint8_t far = before(3), near = before(1);
    return far == 0xCD || far == 0xC4 || far == 0xCC || far == 0xD4 || far == 0xDC || (near & 0xC7) == 0xC7;
}

/// The same for the scope that is being walked. It is walked again if the answer changes.
bool Analyzer::follows_call(const Walk& w, Loc at) {
    asked_calls[at].insert(w.sid);
    return follows_call(at);
}

/// Note which instructions there are in front of each place. Returns whether something that
/// was asked before has another answer now.
///
/// What is walked can depend on the answer. So nothing is forgotten when code is not reached any
/// more: the bytes of that code would give the old answer again, and so on forever.
bool Analyzer::learn_calls() {
    std::vector<std::pair<Loc, bool>> before;
    for (const auto& [at, _] : asked_calls) before.emplace_back(at, follows_call(at));
    for (const ScopeId s : live_scopes()) {
        for (const Instr& i : sc[s].instrs) {
            const auto kind = i.flow().kind;
            // Where code overlaps, a call counts more than an instruction around it.
            calls_before[beside(i.loc, i.next_addr())] |= kind == Flow::Call || kind == Flow::CallIf;
        }
    }
    bool changed = false;
    for (const auto& [at, answer] : before) {
        if (follows_call(at) == answer) continue;
        for (const ScopeId s : *asked_calls.get(at)) {
            if (!sc[s].entry) continue;
            rewalk(s);
            changed = true;
        }
    }
    return changed;
}

/// Whether code of this routine or another routine is known to start at `at`. If that address is
/// on the stack, it was put there to return to: `ld hl, Back; push hl`, and then a row of
/// comparisons that jump to code which ends with `ret`.
bool Analyzer::starts_code(FuncId func, Ctx ctx, Loc at) {
    const auto walked = [&](Ctx c) { return f[func].starts.contains({c, at}) || f[func].owner.contains({c, at}); };
    const FuncId* routine = by_entry.get(at);
    return (walked(ctx) || walked(0) || (routine && !f[*routine].retired)) && plausible(at);
}

/// Walk scopes again that ended with a return to a place where no code was known, if there is
/// some now, or right before it. Which path is walked first must not decide that.
bool Analyzer::look_again_at_returns() {
    bool changed = false;
    for (auto& [at, odd] : odd_returns) {
        // This must not go back and forth forever.
        if (odd.changes > 4) continue;
        bool known = false;
        for (const ScopeId s : std::exchange(odd.scopes, {})) {
            const Scope& x = sc[s];
            if (!x.entry) continue;
            if (starts_code(x.func, x.ctx, at) || follows_dispatch(x.func, x.ctx, at) || (x.func != MAIN && sets_stack(at) && f[MAIN].starts.contains({0, at}))) {
                rewalk(s);
                known = true;
            } else {
                odd.scopes.insert(s);
            }
        }
        if (known) odd.changes++;
        changed = changed || known;
    }
    return changed;
}

/// Whether that is a call of `routine`.
bool Analyzer::follows_call_of(Loc at, Loc routine) const {
    if (!follows_call(at) || (is_banked(at) && is_banked(routine) && bank_of(at) != bank_of(routine))) return false;
    const uint8_t near = byte_before(at, 1).value_or(0);
    const unsigned to = near << 8 | byte_before(at, 2).value_or(0);
    return to == addr_of(routine) || ((near & 0xC7) == 0xC7 && (near & 0x38u) == addr_of(routine));
}

/// Where the address `a` can be, in whichever bank, if calls in this routine return there, also
/// calls of routines that are walked inside it.
std::set<Loc> Analyzer::after_own_calls(const Walk& w, uint16_t a) const {
    std::set<Loc> out;
    const auto look = [&](Loc at) {
        if (is_banked(at) && addr_of(at) + length(rom->byte(at)) == a) out.insert(loc(bank_of(at), a));
    };
    for (const SiteId x : w.sites) look(sites[x].loc);
    for (const ScopeId s : f[w.f].scopes) {
        const Scope& x = sc[s];
        if (!x.entry) continue;
        for (const SiteId call : x.sites) look(sites[call].loc);
        for (Ctx ctx = x.ctx; ctx != 0; ctx = frames[ctx].parent) look(frames[ctx].site);
    }
    return out;
}

/// Whether the routine has a jump right before `at`, mostly to a computed address. Then
/// `at` was put on the stack by hand, so that what is jumped to returns there. A call that was
/// executed can have done that too, so the routines called in the frames count as well.
bool Analyzer::follows_dispatch(FuncId func, Ctx within, Loc at) const {
    constexpr uint8_t RET = 0xC9, JP_HL = 0xE9, JP = 0xC3, JR = 0x18;
    if (addr_of(at) >= 0x8000) return false;
    const auto is_jump = [&](uint16_t length, uint8_t op) {
        if (addr_of(at) < length) return false;
        const Loc before = at - length;
        if (rom->byte(before) != op) return false;
        for (Ctx ctx = within; ctx != 0; ctx = frames[ctx].parent) {
            if (is_ours(func, ctx, before) || f[frames[ctx].func].owner.contains({0, before})) return true;
        }
        return is_ours(func, 0, before);
    };
    return is_jump(1, RET) || is_jump(1, JP_HL) || is_jump(3, JP) || is_jump(2, JR);
}

void Analyzer::ret(Walk& w, State st, Cause cond) {
    const auto before = w.log.touched_return;
    const auto [base, off] = ar.base_offset(st.r[reg::SP]);
    Env here = env(w.f, w.sid, w.at, w.log);
    const auto pushed = lost_address(st);
    const auto from = loose_stack(st.r[reg::SP]);
    const E found = ar.eval(st.pop(here));
    if (from) {
        const auto parts = ar.symbols(found);
        const bool read = std::any_of(parts.begin(), parts.end(), [&](E e) { return ar.node(e).op == Op::Load && ar.node(e).a == *from; });
        w.popped.push_back({w.at, *from, read});
    }
    const E v = pushed.value_or(found);
    const Node n = ar.node(v);
    if (n.op == Op::In && n.b == KEY_RET) w.log.touched_return = before;
    if (!base && !is_start(w.f) && !ar.as_const(v)) {
        // The routine has set the stack pointer to a fixed address. What is there
        // was left by one of its callers.
        transfer(w, st, v, JumpKind::Ret, cond);
        return;
    }
    // If the stack depth is not known here, assume pushes and pops balance.
    if (base && origin(w.f).routine) {
        const E own = ar.sym(Op::In, w.f, reg::SP, 0);
        const auto syms = ar.symbols(v);
        // What was pushed on this stack just now is known, also if it was read from a table before.
        // Unless it was taken from the stack: `pop hl`, and `push hl` before the `ret`.
        const bool ours = w.pushed > 0 && ar.is_stack_addr(*base);
        const bool untracked = std::any_of(syms.begin(), syms.end(), [&](E s) {
            const Node x = ar.node(s);
            if (x.op != Op::Load || !ours) return x.op == Op::Load;
            const auto from = ar.base_offset(x.a).first;
            return from && ar.is_stack_addr(*from);
        });
        if (*base != own && untracked && ar.is_stack_addr(*base)) {
            const Paths paths = follow_paths(w, st, v, cond);
            w.end.partly = paths.found && paths.odd;
            if (paths.found && !paths.others) return;
        }
        if (*base != own && untracked) {
            // A stack pointer loaded from memory is a task switch: control goes
            // to wherever the other stack says, and in time comes back here as
            // if by a normal return.
            if (!ar.is_stack_addr(*base)) {
                // New tasks, by the bank that is selected then. Each has a stack of its own and
                // does not come back, so it is no part of this routine.
                std::map<std::optional<uint16_t>, std::vector<Loc>> starts;
                const auto targets = indirect(w, st, v, JumpKind::Ret, cond);
                const JumpId id = w.jumps.back();
                jumps[id].assumed_banks.clear();
                for (const Loc to : targets) {
                    Jump& j = jumps[id];
                    if (const auto start = j.planted.find(to); start != j.planted.end()) {
                        std::optional<uint16_t> bank = is_banked(to) ? std::optional(bank_of(to)) : std::nullopt;
                        // If the target is a guess anyway, so is the bank.
                        if (!st.bank(ar) && start->second.bank && j.targets.at(to) == Proof::Guess) {
                            j.assumed_banks.insert(*start->second.bank);
                            if (!bank) bank = start->second.bank;
                        }
                        starts[bank].push_back(to);
                    } else if (!follows_call(w, to)) {
                        // Where a call returns to is covered by the normal return, or else by
                        // `find_reentries`.
                        go(w, st, to, EdgeKind::Indirect, cond);
                    }
                }
                for (const auto& [bank, tasks] : starts) {
                    State then = st;
                    if (bank) then.set_bank(ar, *bank);
                    start_over(w, then, tasks, cond);
                }
                w.end = {End::Edges};
                // What the other tasks do in the meantime. What comes back is what the task that
                // goes on next had in the registers when it came here, not what this one had.
                st.blur(leads, others_write);
                for (Key r = 0; r < NREG; r++) {
                    const E held = ar.eval(st.r[r]);
                    if (r == reg::SP || ar.as_const(held)) continue;
                    st.r[r] = ar.eval(ar.sym(Op::Vol, held, r, ar.in_copy(w.at, w.ctx)));
                }
            }
            const E two = ar.k(2);
            st.r[reg::SP] = ar.bin(Op::Add16, own, two);
            edge(w, 0, EXIT, EdgeKind::Return, std::move(st), cond);
            return;
        }
        if (*base == own && off >= 2 && off < 0x8000 && untracked) {
            // Returns past its caller; only meaningful once inlined.
            w.end = {End::NeverReturns};
            return;
        }
    }
    arrive(w, std::move(st), v, cond, false);
}

/// Remember where a call has just put its return address, and what is pushed on
/// top of that.
void Analyzer::note_stack(const State& st) {
    const auto sp = ar.as_const(st.r[reg::SP]);
    if (!sp || *sp < 0xA000 + STACK_ROOM || call_stack.contains(plain_cell(*sp))) return;
    for (int n = -STACK_ROOM; n < 2; n++) call_stack.insert(plain_cell(static_cast<uint16_t>(*sp + n)), {1, 0});
}

/// The number that was pushed last, if that is not certain to be there still. A program that returns
/// could not go on without it, so that is taken to work somehow. The screen can be off, for example.
std::optional<E> Analyzer::lost_address(const State& st) const {
    const auto sp = ar.as_const(st.r[reg::SP]);
    if (!sp || *sp < 0x8000 || keeps_word(*sp)) return std::nullopt;
    const auto byte = [&](uint16_t a) {
        const auto c = st.mem.get(cell_in(st, a));
        return c && c->kind == 0 ? ar.number(c->id) : std::nullopt;
    };
    const auto lo = byte(*sp), hi = byte(static_cast<uint16_t>(*sp + 1));
    if (!lo || !hi) return std::nullopt;
    return ar.k(static_cast<uint16_t>(*hi << 8 | *lo));
}

/// Call the routines at `to`, after `next` was pushed.
std::optional<State> Analyzer::enter_call(Walk& w, const State& st, const std::vector<Loc>& to, Loc next, Cause cond) {
    const auto sp = ar.as_const(st.r[reg::SP]);
    if (sp && *sp < 0x8000) {
        // Nothing can be pushed in ROM, so they return to what is there.
        Env here = env(w.f, w.sid, w.at, w.log);
        if (ar.as_const(ar.eval(st.top(here))) != addr_of(next)) {
            return_by_hand(w.f, &Func::stack_in_rom);
            for (const Loc t : to) go(w, st, t, to.size() == 1 ? EdgeKind::Jump : EdgeKind::Indirect, cond);
            return std::nullopt;
        }
    }
    return enter(w, st, to, Back{next}, cond);
}

/// Call an address held in an AST.
std::optional<State> Analyzer::call_to(Walk& w, State st, E dest, Loc next, Cause cond, JumpKind kind) {
    const E hi = ar.k(addr_of(next) >> 8);
    const E lo = ar.k(addr_of(next) & 0xFF);
    Env here = env(w.f, w.sid, w.at, w.log);
    st.push(here, hi, lo);
    note_stack(st);
    const auto targets = indirect(w, st, dest, kind, cond);
    if (targets.empty()) return std::nullopt;
    return enter_call(w, st, targets, next, cond);
}

std::optional<State> Analyzer::call(Walk& w, State st, uint16_t addr, Loc next, Cause cond) {
    const E hi = ar.k(addr_of(next) >> 8);
    const E lo = ar.k(addr_of(next) & 0xFF);
    Env here = env(w.f, w.sid, w.at, w.log);
    st.push(here, hi, lo);
    note_stack(st);
    if (const auto to = land(w.at, st, addr)) return enter_call(w, st, {*to}, next, cond);
    const auto targets = indirect(w, st, ar.k(addr), JumpKind::BankedCall, cond);
    if (targets.empty()) return std::nullopt;
    return enter_call(w, st, targets, next, cond);
}

/// The same jump often exists several times, inside different callers. If it reads
/// the same table there, start with the targets that are known already. What does
/// not hold here is taken out again when this copy is evaluated.
void Analyzer::copy_targets(JumpId id) {
    Jump& j = jumps[id];
    const auto slot = table_read(j.dest);
    const auto base = slot ? table_base(*slot) : std::nullopt;
    if (!base) return;
    const auto bank = ar.as_const(j.bank);
    for (const JumpId other : copies[j.loc]) {
        const Jump& o = jumps[other];
        if (other == id || !o.solved || o.targets.empty() || o.kind != j.kind) continue;
        const auto theirs = table_read(o.dest);
        if (!theirs || table_base(*theirs) != base) continue;
        if (in_switchable(*base) && !is_banked(j.loc) && (!bank || ar.as_const(o.bank) != bank)) continue;
        for (const auto& [to, proof] : o.targets) {
            const bool same_bank = !is_banked(to) || is_banked(j.loc) || (bank && ar.as_const(o.bank) == bank);
            if (same_bank && !rejected.contains(to)) j.targets.emplace(to, proof == Proof::Proven ? Proof::Likely : proof);
        }
        if (!j.targets.empty()) return;
    }
}

/// Register an indirect jump and return the targets known so far.
std::vector<Loc> Analyzer::indirect(Walk& w, const State& st, E dest, JumpKind kind, Cause cond) {
    dest = ar.eval(dest);
    const E bank = ar.eval(st.bank_expr(ar));
    const JumpId id = note_jump(w, kind);
    std::optional<Loc> now;
    if (const auto a = ar.as_const(dest)) now = land(w.at, st, *a);
    bool fine = false;
    if (now) {
        if (addr_of(*now) >= 0x8000) {
            const auto op = code_byte(st, *now, 0);
            const RamByte* stored = stored_in(addr_of(*now));
            fine = op ? *op != 0 && *op != 0xFF : stored && (stored->more || !stored->numbers.empty());
        }
        fine = fine || plausible(*now);
    }
    Jump& j = jumps[id];
    const auto stack = ar.base_offset(st.r[reg::SP]).first;
    j.switched = kind == JumpKind::Ret && stack && !ar.is_stack_addr(*stack);
    const auto popped = kind == JumpKind::Ret ? ar.as_const(st.r[reg::SP]) : std::nullopt;
    j.stack_in_rom = popped && static_cast<uint16_t>(*popped - 2) < 0x8000;
    if (j.switched) j.registers = st.r;
    j.dest = dest;
    j.bank = bank;
    j.conds = under(w, cond).second;
    if (now) {
        j.targets.clear();
        j.withheld.clear();
        j.problem.reset();
        if (fine) {
            j.targets.emplace(*now, Proof::Proven);
        } else {
            j.problem = show_loc(*now) + " does not look like code";
        }
        j.latest = j.targets;
    } else if (j.targets.empty() && !j.solved) {
        copy_targets(id);
    }
    w.jumps.push_back(id);
    w.end = {j.targets.empty() ? End::Unresolved : End::Edges};
    std::vector<Loc> out;
    for (const auto& [to, _] : j.targets) out.push_back(to);
    return out;
}

/// Jump to an address held in an AST.
void Analyzer::transfer(Walk& w, const State& st, E dest, JumpKind kind, Cause cond) {
    const auto targets = indirect(w, st, dest, kind, cond);
    const Ctx ctx = leave_frames(w, st);
    const auto back = return_address(w, st);
    const bool fixed_stack = kind == JumpKind::Ret && !is_start(w.f) && !ar.base_offset(st.r[reg::SP]).first;
    const bool pushed = back && by_hand(w, st, *back);
    std::vector<Loc> routines, left;
    for (const Loc to : targets) {
        const bool ours = is_ours(w.f, ctx, to);
        if (fixed_stack && !ours && follows_call(w, to)) {
            left.push_back(to);
        } else if (back && (!ours || (pushed && is_routine(w, to))) && !comes_back(w, st, to)) {
            // All at once: there is only one site for this instruction.
            routines.push_back(to);
        } else {
            go(w, st, to, EdgeKind::Indirect, cond);
        }
    }
    if (!left.empty()) {
        start_over(w, st, left, cond);
    } else if (!routines.empty()) {
        tail_call(w, st, routines, *back, cond);
    }
}

// ----- Calls ----------------------------------------------------------------

bool Analyzer::can_inline(Ctx ctx, FuncId g) const {
    for (int depth = 0; ctx != 0; depth++) {
        if (frames[ctx].func == g || depth >= 8) return false;
        ctx = frames[ctx].parent;
    }
    return true;
}

void Analyzer::set_inline(FuncId id, Loc why) {
    if (std::exchange(f[id].inlined, true)) return;
    f[id].inline_why = why;
    wake_callers(id);
    // What follows a call of this routine need not be code, so targets that were
    // dropped because of what follows such a call get another chance.
    if (rejected.empty() && !f[id].uses_return) return;
    for (const JumpId j : live_jumps()) {
        const auto to = ar.as_const(jumps[j].dest);
        if (to && jumps[j].targets.empty()) rewalk(jumps[j].scope);
    }
    rejected.clear();
}

void Analyzer::wake_callers(FuncId id) {
    for (const SiteId s : f[id].callers) rewalk(sites[s].scope);
}

/// Call the routines at `to` with their return address on top of the stack.
/// Returns the state after they return, or nothing if none does. Routines that
/// must be inlined get an edge instead.
std::optional<State> Analyzer::enter(Walk& w, const State& st, const std::vector<Loc>& to, Back back, Cause cond) {
    std::vector<FuncId> callees;
    bool inlined = false, lost = false;
    // The frame of a call that is walked inside this routine.
    const auto frame_of = [&](FuncId g, bool copied) {
        const Ctx ctx = frame_ids.get_or({w.ctx, w.at}, [&] {
            if (copied) f[g].copies++;
            frames.push_back({w.ctx, w.at, g});
            return static_cast<Ctx>(frames.size() - 1);
        });
        // The stack pointer can have another name than last time. Then the
        // scopes in this frame see that too and are walked again.
        f[w.f].slots[ctx] = st.r[reg::SP];
        return ctx;
    };
    for (const Loc t : to) {
        const FuncId g = func_at(t, w.at);
        const bool inside = f[g].inlined || stack_matters.contains({Spot{w.f, {w.ctx, w.at}}, g});
        // A routine that walks over data after the call, such as "print the
        // following string", can simply be executed.
        if (inside && f[g].has_loop && to.size() == 1 && back.next) {
            if (auto past = run_past(w, st, g)) {
                link_site(w, st, {g}, cond);
                if (past->returned) {
                    go(w, std::move(past->state), past->to, EdgeKind::AfterCall, cond);
                } else {
                    if (is_banked(past->to)) past->state.set_bank(ar, bank_of(past->to));
                    edge(w, frame_of(g, false), past->to, EdgeKind::AfterCall, std::move(past->state), cond);
                }
                return std::nullopt;
            }
        }
        const bool enough = !f[g].uses_return && f[g].copies >= MAX_COPIES && !(back.next && frame_ids.contains({w.ctx, w.at}));
        if (inside && g != w.f && !enough && can_inline(w.ctx, g)) {
            Ctx ctx;
            if (back.next) {
                ctx = frame_of(g, true);
            } else {
                ctx = leave_frames(w, st);
            }
            State in = st;
            if (is_banked(t)) in.set_bank(ar, bank_of(t));
            edge(w, ctx, t, EdgeKind::Call, std::move(in), cond);
            inlined = true;
        } else if (f[g].uses_return && back.next) {
            // It does not simply return, so where it goes from here is not known.
            // Usually it is not really running already: its frame was left without
            // anyone noticing, because the stack pointer was not known.
            lost = true;
        } else if (!contains(callees, g)) {
            callees.push_back(g);
        }
    }
    if (callees.empty()) {
        if (lost && !inlined && w.edges.empty()) w.end = {End::Unresolved};
        return std::nullopt;
    }
    const SiteId site = link_site(w, st, callees, cond);
    auto after = run_call(site, callees, back);
    sites[site].by_summary = !after;
    if (!after) after = apply(site, callees);
    if (!after) {
        if (!inlined && w.edges.empty()) w.end = {End::NeverReturns};
        return std::nullopt;
    }
    if (sites[site].by_summary) doubt_results(w, site, callees, *after);
    note_pointers(w, st.mem, after->mem);
    // The caller's code is what is mapped when control comes back.
    if (back.next && is_banked(*back.next)) after->set_bank(ar, bank_of(*back.next));
    if (inlined && back.next) {
        edge(w, w.ctx, *back.next, EdgeKind::AfterCall, std::move(*after), cond);
        return std::nullopt;
    }
    return after;
}

/// List the cells at symbolic addresses that a call or a loop left behind among
/// what the scope stores itself.
void Analyzer::note_pointers(Walk& w, const PMap& before, const PMap& after) const {
    before.upper().diff(after.upper(), [&](Key k, int size, auto, PMap::Maybe now) {
        for (Key n = 0; now && n < Key{1} << size; n++) {
            if (!is_loose(ar, k + n)) continue;
            const E addr = (k + n) & ~SYM;
            w.log.wild.emplace_back(w.at, addr);
            w.log.wild_values.emplace_back(addr, tree_of(ar, k + n, *now));
        }
    });
}

/// Execute a call to a routine that returns somewhere other than right after the
/// call. Returns where that is, and the state there. It can also end at an address that the
/// routine itself has pushed. The call goes on there then, so that is walked in its frame.
std::optional<Analyzer::Past> Analyzer::run_past(const Walk& w, const State& st, FuncId g) {
    const Spot spot{w.f, {w.ctx, w.at}};
    if (const auto* known = ran_past.get(spot)) {
        if (known->first == st) return known->second;
    }
    std::optional<Past> result;
    if (auto r = run(w.f, st, f[g].entry, Stop{}, spot, false)) {
        const auto [base, off] = ar.base_offset(st.r[reg::SP]);
        const auto [now_base, now_off] = ar.base_offset(r->state.r[reg::SP]);
        const bool returned = base != now_base || static_cast<int16_t>(now_off - off) >= 2;
        if (returned || (g != w.f && can_inline(w.ctx, g))) result = Past{r->to, std::move(r->state), returned};
    }
    ran_past.insert(spot, {st, result});
    return result;
}

/// Record that the scope being walked calls `callees` in state `st`.
SiteId Analyzer::link_site(Walk& w, const State& st, const std::vector<FuncId>& callees, Cause cond) {
    const uint32_t step = w.linked++;
    const SiteId site = site_ids.get_or({{w.f, {w.ctx, w.at}}, step}, [&] {
        Site s{};
        s.func = w.f;
        s.loc = w.at;
        s.step = step;
        s.state = st;
        s.changed_at = walks;
        w.news = true;
        sites.push_back(std::move(s));
        return static_cast<SiteId>(sites.size() - 1);
    });
    w.sites.push_back(site);
    Site& s = sites[site];
    Conds conds = under(w, cond).second;
    w.news = w.news || s.scope != w.sid || s.callees != callees || s.conds != conds || s.state != st;
    for (const FuncId g : std::exchange(s.callees, callees)) {
        if (!contains(callees, g)) f[g].callers.erase(site);
    }
    s.scope = w.sid;
    s.by_summary = false;
    s.conds = std::move(conds);
    if (s.state != st) {
        s.changed_at = walks;
        s.state = st;
    }
    const Node n = ar.node(st.r[reg::IME]);
    const bool ime = n.op == Op::Const ? n.a != 0 : n.op != Op::In || f[w.f].ime_on;
    for (const FuncId g : callees) {
        if (f[g].callers.insert(site).second) f[g].changed_at = walks;
        if (std::exchange(f[g].retired, false)) rewalk(f[g].first());
        if (ime && !f[g].ime_on) {
            f[g].ime_on = true;
            for (const ScopeId x : f[g].scopes) {
                const auto& reads = sc[x].reads;
                const bool changes =
                    std::any_of(reads.begin(), reads.end(), [&](Key k) { return handlers.write(leads.banks, k) != 0; });
                if (changes || !sc[x].sites.empty() || meets_interrupts(sc[x])) rewalk(x);
            }
        }
    }
    return site;
}

/// Fill a call site's values into its callees' results.
std::optional<State> Analyzer::apply(SiteId site, const std::vector<FuncId>& callees) {
    std::vector<State> results;
    for (const FuncId g : callees) {
        if (auto r = apply_one(site, g, Results::Named)) results.push_back(std::move(*r));
    }
    if (results.empty()) return std::nullopt;
    State st = std::move(results[0]);
    if (results.size() == 1) return st;
    // Several possible callees: what they leave alike stays as it is.
    const Content own{static_cast<uint32_t>(Op::Out), site};
    for (size_t i = 1; i < results.size(); i++) {
        for (Key r = 0; r < NREG; r++) {
            if (st.r[r] == results[i].r[r]) continue;
            const E v = ar.eval(st.r[r]);
            const bool same = v == ar.eval(results[i].r[r]);
            st.r[r] = same ? v : ar.sym(Op::Out, site, r, 0);
        }
        std::vector<Block> differ;
        st.blurred.overlay(results[i].blurred);
        st.mem.diff(results[i].mem, [&](Key k, int size, PMap::Maybe x, PMap::Maybe y) {
            const bool trees = x && y && x->kind == 0 && y->kind == 0;
            if (trees && ar.eval(x->id) == ar.eval(y->id)) return differ.push_back({k, size, {0, ar.eval(x->id)}});
            if (!is_sym(k)) return differ.push_back({k, size, own});
            for (Key n = 0; n < Key{1} << size; n++) differ.push_back({k + n, 0, own});
        });
        for (const Block& b : differ) {
            if (b.content == own && is_loose(ar, b.key)) {
                lose(st, b.key);
            } else {
                st.mem.put(b.key, b.size, b.content);
            }
        }
    }
    return st;
}

/// The high halves of the register pairs that can point somewhere.
constexpr std::array<Key, 3> PAIRS = {reg::B, reg::D, reg::H};

/// Where a pointer is after the call, if the callee moves it through data in ROM
/// until it finds something: the end of a text, say. Everything else the callee
/// does in the meantime does not matter for that.
std::optional<uint16_t> Analyzer::scan(SiteId site, FuncId g, Key hi) {
    const State& after = *f[g].summary;
    const E end = ar.eval(ar.make(Op::Concat, after.r[hi], after.r[hi + 1]));
    const auto halves = ar.symbols(end);
    if (halves.size() != 2) return std::nullopt;
    const bool ordered = ar.node(halves[0]).b < ar.node(halves[1]).b;
    const E high = halves[ordered ? 0 : 1], low = halves[ordered ? 1 : 0];
    const Node x = ar.node(high), y = ar.node(low);
    if (x.op != Op::Phi || !is_register_pair(x, y) || sc[x.a].func != g) return std::nullopt;
    const ScopeId loop = x.a;
    // First the pointer itself, then what is known about the call.
    std::vector<Pin> env = {{high, uint16_t{0}}, {low, uint16_t{0}}};
    for (Key r = 0; r < NREG; r++) {
        if (const auto v = ar.number(sites[site].state.r[r])) env.emplace_back(ar.sym(Op::In, g, r, 0), *v);
    }
    std::optional<uint16_t> at;
    std::vector<std::pair<E, const Conds*>> steps;
    const auto arrive_with = [&](const State& st, const Conds* conds) {
        const E first = value(g, st, x.b);
        const E second = value(g, st, y.b);
        const E to = ar.bin(Op::Concat, first, second);
        const auto needs = ar.symbols(to);
        if (contains(needs, high) || contains(needs, low)) {
            steps.emplace_back(to, conds);
            return true;
        }
        const auto v = ar.eval_env(to, env);
        if (!v || (at && *at != *v)) return false;
        at = v;
        return true;
    };
    static const Conds NONE;
    if (at_entry(sc[loop]) && !arrive_with(f[g].init, &NONE)) return std::nullopt;
    for (const Edge* e : arrivals(loop)) {
        if (!arrive_with(e->state, &e->conds)) return std::nullopt;
    }
    if (!at || steps.empty()) return std::nullopt;
    const auto ruled_out = [&](const Conds& conds) {
        return std::any_of(conds.begin(), conds.end(), [&](const auto& c) {
            const auto v = ar.eval_env(c.first, env);
            return v && (*v == 1) != c.second;
        });
    };
    const Conds& leaving = sc[f[g].exit].conds;
    for (int n = 0; n < MAX_SCAN; n++) {
        env[0].second = static_cast<uint16_t>(*at >> 8);
        env[1].second = static_cast<uint16_t>(*at & 0xFF);
        std::optional<uint16_t> next;
        for (const auto& [to, conds] : steps) {
            if (ruled_out(*conds)) continue;
            const auto v = ar.eval_env(to, env);
            if (!v || (next && *next != *v)) return std::nullopt;
            next = v;
        }
        // It has to be clear whether it goes on.
        if (ruled_out(leaving) != next.has_value()) return std::nullopt;
        if (!next) return ar.eval_env(end, env);
        at = next;
    }
    return std::nullopt;
}

/// Collect the cells that can be different after a task switch: all that anything
/// writes. Returns whether there are new ones that matter.
bool Analyzer::watch_tasks() {
    std::vector<JumpId> switches;
    for (const JumpId id : live_jumps()) {
        if (jumps[id].switched) switches.push_back(id);
    }
    const bool changed = find_reentries(switches);
    if (switches.empty()) {
        // The only one was in code that turned out to be none. Later passes know more, so this
        // can be taken back, but not forever.
        if (others_write.empty() || tasks_forgotten >= 4) return changed;
        tasks_forgotten++;
        others_write = {};
        return true;
    }
    PMap now = others_write;
    for (const auto& [k, _] : stores()) {
        if (is_mem(k) && !is_sym(k) && !call_stack.contains(k)) now.insert(k, {1, 0});
    }
    now.overlay(leads.all);
    if (now == others_write) return changed;
    others_write = std::move(now);
    for (const JumpId id : switches) rewalk(jumps[id].scope);
    for (const auto& [to, _] : reentries) rewalk_before(to);
    return true;
}

/// The returns with another stack pointer whose registers can be there at `at`: those that
/// lead there, or the one that is there.
std::vector<JumpId> Analyzer::switches_at(Loc at) const {
    std::vector<JumpId> out;
    if (const Reentry* again = reentries.get(at)) out = again->from;
    if (const auto* here = copies.get(at)) {
        for (const JumpId id : *here) {
            if (jumps[id].switched && contains(sc[jumps[id].scope].jumps, id)) out.push_back(id);
        }
    }
    return out;
}

/// Walk the code that hands over a state at `at` once more.
void Analyzer::rewalk_before(Loc at) {
    for (const ScopeId s : live_scopes()) {
        const auto& code = sc[s].instrs;
        const bool goes_past = std::any_of(code.begin(), code.end(), [&](const Instr& i) { return i.loc == at; });
        const bool leads_there = std::any_of(sc[s].succ.begin(), sc[s].succ.end(), [&](const Edge& e) { return sc[e.to].loc == at; });
        const bool calls = std::any_of(sc[s].sites.begin(), sc[s].sites.end(), [&](SiteId x) {
            return std::any_of(sites[x].callees.begin(), sites[x].callees.end(), [&](FuncId g) { return f[g].entry == at; });
        });
        if (goes_past || leads_there || calls) rewalk(s);
    }
}

/// Collect the places that returns with another stack pointer lead to although the routine
/// that was called there is not the one that returns. Returns whether anything is new.
bool Analyzer::find_reentries(const std::vector<JumpId>& switches) {
    FxMap<Loc, Reentry> now;
    const auto fixed = [&](JumpId id) {
        std::array<std::optional<uint16_t>, NREG> out;
        for (Key r = 0; r < NREG; r++) out[r] = ar.number(jumps[id].registers[r]);
        return out;
    };
    const auto add = [&](Loc to, const std::vector<JumpId>& from, const auto& numbers) {
        const bool first = !now.contains(to);
        Reentry& x = now[to];
        for (const JumpId id : from) {
            if (!contains(x.from, id)) x.from.push_back(id);
        }
        for (Key r = 0; r < NREG; r++) {
            if (first) x.fixed[r] = numbers[r];
            else if (x.fixed[r] != numbers[r]) x.fixed[r].reset();
        }
    };
    for (const JumpId id : switches) {
        const Jump& j = jumps[id];
        for (const auto& [to, _] : j.targets) {
            if (follows_call(to) && !follows_call_of(to, f[j.func].entry)) add(to, {id}, fixed(id));
        }
    }
    // Later passes know more, so this can shrink, but not forever.
    if (reentries_changed >= 8) {
        for (const auto& [to, x] : reentries) add(to, x.from, x.fixed);
    }
    for (auto& [_, x] : now) std::sort(x.from.begin(), x.from.end());
    std::vector<Loc> other;
    for (const auto& [to, x] : now) {
        const Reentry* old = reentries.get(to);
        if (!old || !(*old == x)) other.push_back(to);
    }
    for (const auto& [to, _] : reentries) {
        if (!now.contains(to)) other.push_back(to);
    }
    if (other.empty()) return false;
    reentries = std::move(now);
    reentries_changed++;
    for (const Loc to : other) rewalk_before(to);
    // What was executed can have gone past such a place.
    forget_runs();
    for (const ScopeId s : live_scopes()) {
        if (!sc[s].loop) continue;
        sc[s].loop->tried.reset();
        enqueue(s);
    }
    return true;
}

/// Scans depend on loops that can have changed since without the callee's results
/// becoming any different.
bool Analyzer::rescan() {
    bool changed = false;
    std::vector<std::pair<std::pair<SiteId, FuncId>, std::array<std::optional<uint16_t>, 3>>> all;
    for (const auto& [key, ends] : scans) all.emplace_back(key, ends);
    for (const auto& [key, ends] : all) {
        const auto [site, g] = key;
        if (!contains(sites[site].callees, g) || !f[g].summary || unsteady.contains(key)) continue;
        for (size_t n = 0; n < PAIRS.size(); n++) {
            if (!ends[n] || scan(site, g, PAIRS[n]) == ends[n]) continue;
            // What does not come to rest is not known.
            if (++rescans[key] > 8) unsteady.insert(key);
            scans.insert(key, {});
            rewalk(sites[site].scope);
            changed = true;
            break;
        }
    }
    return changed;
}

bool Analyzer::same_bank(E a, E b) const {
    const E x = selected_work_bank(ar, a), y = selected_work_bank(ar, b);
    return x == y;
}

/// Fill a call site's values into the results of one callee. With `Named`,
/// results that depend on more than the inputs are named after the site;
/// otherwise they keep referring to the callee's own symbols.
std::optional<State> Analyzer::apply_one(SiteId site, FuncId g, Results how) {
    const bool name = how == Results::Named;
    // Nothing below adds routines or sites, so these stay valid.
    const Func& callee = f[g];
    if (!callee.summary) return std::nullopt;
    const FuncId caller = sites[site].func;
    const State& before = sites[site].state;
    const std::optional<SiteId> namer = name ? std::optional(site) : std::nullopt;
    FxMap<E, E> memo;
    const auto filled = [&](Key k, E v) {
        return how == Results::Apart ? fill_apart(site, g, v, memo) : fill(namer, site, g, k, v, memo);
    };
    State st = before;
    for (Key r = 0; r < NREG; r++) {
        const E v = filled(r, callee.summary->r[r]);
        st.r[r] = read_at_once(r) ? ar.eval(v) : v;
    }
    for (size_t n = 0; name && n < PAIRS.size(); n++) {
        const Node x = ar.node(st.r[PAIRS[n]]);
        if (x.op != Op::Out || x.a != site) continue;
        const auto end = unsteady.contains({site, g}) ? std::nullopt : scan(site, g, PAIRS[n]);
        scans[{site, g}][n] = end;
        if (!end) continue;
        st.r[PAIRS[n]] = ar.k(*end >> 8);
        st.r[PAIRS[n] + 1] = ar.k(*end & 0xFF);
    }
    // Where the callee's stores through pointers lead here: to a known cell, to a cell
    // at a symbolic address, or to ROM.
    std::vector<std::optional<Key>> places;
    PMap reached;
    for (const Block& b : callee.varying) {
        if (!is_sym(b.key)) continue;
        const E addr = ar.eval(how == Results::Apart ? fill_apart(site, g, b.key & ~SYM, memo)
                                                    : fill(std::nullopt, site, g, reg::SP, b.key & ~SYM, memo));
        auto a = ar.as_const(addr);
        if (const Pointer* p = a ? nullptr : pointers.get({sites[site].scope, addr})) {
            a = p->only;
            if (a && name) settled_by_calls.push_back({sites[site].loc, addr, true});
        }
        if (!a) {
            places.push_back(SYM | addr);
        } else if (*a < 0x8000) {
            places.push_back(std::nullopt);
        } else {
            places.push_back(plain_cell(*a));
            reached.insert(*places.back(), {1, 0});
        }
    }
    // A callee that selects another bank, or stores in one of several. If it selects the
    // same one again in the end, only what it stored has changed.
    const auto nobody = [](Key) {};
    PMap blurred = callee.blurred;
    if (leads.banks.cart != 0 || leads.banks.work != 0) {
        const Key svbk = mem_key(0, 0xFF70);
        const auto leave = [&](uint16_t area, bool restored) {
            if (restored) {
                blurred = without_switches(leads.banks, area, callee.summary->mem, std::move(blurred));
            } else {
                st.switch_bank(ar, leads, area, nobody);
            }
        };
        if (leads.banks.cart != 0) {
            leave(0xA000, before.r[reg::RAM_BANK] == st.r[reg::RAM_BANK] &&
                              before.r[reg::BANK_MODE] == st.r[reg::BANK_MODE]);
        }
        if (leads.banks.work != 0) {
            // A register that has what it had at the start is not in `mem`.
            const auto c = callee.summary->mem.get(svbk);
            leave(0xD000, !c || same_bank(filled(svbk, tree_of(ar, svbk, *c)), handed_over(sites[site], svbk)));
        }
        callee.summary->mem.each([&](Key k, int size, Content) {
            if (is_mem(k)) st.meet(leads, k, size);
        });
    }
    // What the caller has stored through pointers can be where the callee stores.
    if (behind_pointers(st)) {
        PMap theirs = reached;
        callee.summary->mem.each([&](Key k, int size, Content) {
            if (!is_mem(k)) return;
            leads.banks.parts(k, size, [&](Key at, int n) { theirs.put(leads.banks.any(at), n, {1, 0}); });
        });
        st.separate(ar, leads, [&](const PMap& cells) {
            return share_cells(cells, callee.summary->mem) || share_cells(cells, theirs);
        });
        const PMap mine = st.mem;
        for (const auto& to : places) {
            if (to && is_loose(ar, *to)) st.blur_others(ar, leads, *to & ~SYM, mine);
        }
    }
    if (!st.blurred.empty()) {
        // What the callee stores for certain is known again.
        callee.summary->mem.each([&](Key k, int size, Content) {
            if (!is_sym(k)) st.blurred.erase(k, size);
        });
    }
    st.blurred.overlay(blurred);
    st.mem.overlay(callee.constant);
    const Origin from = origin(caller);
    // To `set` a cell means that its content is known. What a handler or another task can have
    // done in the callee after the last store there still counts.
    const auto set = [&](Key k, int size, Content c) {
        st.set(ar, from, k, size, c);
        blurred.within(k, size, [&](Key x, int n, PMap::Maybe changed) {
            if (changed) st.blurred.put(x, n, *changed);
        });
    };
    if (name) {
        auto* known = named_cells.get({site, g});
        if (!known || known->first != callee.changed_at) {
            PMap cells;
            for (const Block& b : callee.named) cells.put(b.key, b.size, {static_cast<uint32_t>(Op::Out), site});
            named_cells.insert({site, g}, {callee.changed_at, std::move(cells)});
            known = named_cells.get({site, g});
        }
        st.mem.overlay(known->second);
    } else {
        for (const Block& b : callee.named) {
            // A symbol of the callee contains no inputs to fill in.
            Content c = b.content;
            if (c.kind == 0) c.id = filled(b.key, c.id);
            else if (how == Results::Apart) c.kind |= CALLEE << 8;
            set(b.key, b.size, c);
        }
    }
    size_t place = 0;
    for (const Block& b : callee.varying) {
        if (!is_sym(b.key)) {
            const E v = filled(b.key, tree_of(ar, b.key, b.content));
            // The tree is the same for all cells of the block. Named after the
            // site, each has its own symbol.
            const Content c = content_of(ar, b.key, v), named{static_cast<uint32_t>(Op::Out), site};
            set(b.key, b.size, b.size == 0 || c == named ? c : Content{0, v});
            continue;
        }
        const auto to = places[place++];
        if (!to) continue;
        st.meet(leads, *to, nobody);
        st.set(ar, from, *to, filled(*to, tree_of(ar, b.key, b.content)));
        // Another store in the callee may have gone there after this one.
        if (callee.uncertain.contains(b.key)) st.blurred.insert(*to, {1, 0});
    }
    // The callee may not know which bank is selected although the caller does.
    const auto translate = [&](uint16_t first) {
        if (!leads.banks.switched(first)) return;
        const Key here = cell_in(st, first);
        if (leads.banks.selected(here)) return;
        const auto [start, size] = Banks::area(first);
        std::vector<std::pair<Key, E>> known;
        callee.summary->mem.within(mem_key(Banks::ANY, start), size, [&](Key k, int n, PMap::Maybe c) {
            for (Key i = 0; c && i < Key{1} << n; i++) {
                const auto mine = st.mem.get(k + i);
                if (mine && !st.blurred.contains(k + i)) known.emplace_back(k + i, tree_of(ar, k + i, *mine));
            }
        });
        for (const auto& [k, v] : known) {
            const Key to = (here & ~Key{0xFFFF}) | (k & 0xFFFF);
            st.meet(leads, to, nobody);
            st.set(ar, from, to, v);
        }
    };
    translate(0xA000);
    translate(0xD000);
    return st;
}

std::optional<State> Analyzer::outcome(SiteId site, FuncId g, Results how) {
    const uint64_t at = std::max(f[g].changed_at, sites[site].changed_at);
    auto& all = how == Results::Apart ? outcomes_apart : outcomes;
    if (const auto* known = all.get({site, g})) {
        if (known->first > at) return known->second;
    }
    auto st = apply_one(site, g, how);
    if (st) all.insert({site, g}, {walks, *st});
    return st;
}

std::optional<State> Analyzer::registers_after(SiteId site, FuncId g, const std::vector<Key>& keys, Conds& conds) {
    if (!f[g].summary) return std::nullopt;
    State st = sites[site].state;
    FxMap<E, E> memo;
    for (const Key k : keys) st.r[k] = fill_apart(site, g, f[g].summary->r[k], memo);
    for (auto& c : conds) c.first = fill_apart(site, g, c.first, memo);
    return st;
}

std::vector<std::pair<FuncId, Registers>> Analyzer::waiting() const {
    std::vector<std::pair<FuncId, Registers>> out;
    for (const Scope& s : sc) {
        if (!s.entry || s.loc == EXIT || s.dead) continue;
        for (const Registers& r : s.halts) out.emplace_back(s.func, r);
        // So is a short loop that only looks at memory.
        const ScopeId id = static_cast<ScopeId>(&s - sc.data());
        const bool spins = s.instrs.size() <= 8 && s.writes.empty() && s.wild.empty() &&
                           std::any_of(s.reads.begin(), s.reads.end(), is_mem) &&
                           std::any_of(s.succ.begin(), s.succ.end(), [&](const Edge& e) { return e.to == id; });
        if (spins && ar.as_const(s.entry->r[reg::IME]) != 0) out.emplace_back(s.func, s.entry->r);
    }
    // A handler's own results are what the next interrupt finds.
    for (FuncId id = 0; id < f.size(); id++) {
        if (f[id].kind.tag == Kind::Interrupt && f[id].summary && !out.empty()) {
            out.emplace_back(id, f[id].summary->r);
        }
    }
    return out;
}

E Analyzer::handed_over(const Site& s, Key k) {
    // The caller can know which bank is selected.
    if (leads.banks.selected(k)) k = cell_in(s.state, static_cast<uint16_t>(k));
    return s.state.get(ar, origin(s.func), opt.cgb, leads, k, ar.handing_over(s.loc, sc[s.scope].ctx));
}

bool Analyzer::handler_came_before(const Site& s, Key k) {
    if (!is_mem(k)) return false;
    if (leads.banks.selected(k)) k = cell_in(s.state, static_cast<uint16_t>(k));
    if (handlers.write(leads.banks, k) == 0 || !s.state.is_blurred(leads, k)) return false;
    // If this routine stored nothing there, it only passes on what it got itself.
    const E own = ar.eval(s.state.stored(ar, origin(s.func), opt.cgb, k));
    const auto others = leads.banks.alike(k);
    return std::any_of(others.begin(), others.end(), [&](Key x) {
        const auto* stored = vol.get(x);
        return stored && std::any_of(stored->begin(), stored->end(), [&](E v) { return ar.eval(v) != own; });
    });
}

/// One result of routine `g`, in the terms of the caller at `site`. With `namer`, a
/// result that depends on anything besides the inputs is named after the call instead.
E Analyzer::fill(std::optional<SiteId> namer, SiteId site, FuncId g, Key k, E v, FxMap<E, E>& memo) {
    if (ar.as_const(v)) return v;
    if (namer && !ar.is_pure(v)) {
        // Perhaps the impure part does not matter for the value.
        v = ar.eval(v);
        if (!ar.is_pure(v)) return ar.sym(Op::Out, *namer, k, 0);
    }
    auto given = [&](E, const Node& n) -> std::optional<E> {
        if (n.op != Op::In || n.a != g || n.b == KEY_RET) return std::nullopt;
        return handed_over(sites[site], n.b);
    };
    E filled = ar.fill(v, memo, given);
    if (ar.weight(filled) > MAX_FILLED) filled = ar.eval(filled);
    if (namer && ar.weight(filled) > MAX_FILLED) return ar.sym(Op::Out, *namer, k, 0);
    return filled;
}

/// The same, evaluated and with the callee's own symbols in the frame `CALLEE`. The caller
/// can have some with the same names, from an earlier run of the same code.
E Analyzer::fill_apart(SiteId site, FuncId g, E v, FxMap<E, E>& memo) {
    const auto given = [&](E, const Node& n) -> std::optional<E> {
        if (n.op != Op::In || n.a != g || n.b == KEY_RET) return std::nullopt;
        return ar.eval(handed_over(sites[site], n.b));
    };
    return ar.reframe(ar.eval(v), memo, given, [](const Node&) { return CALLEE; });
}

/// Update a routine's results and tell its callers if they changed.
void Analyzer::publish(FuncId id) {
    Func& func = f[id];
    const auto& exit = sc[func.exit].entry;
    if (!exit) {
        if (func.summary) {
            func.summary.reset();
            wake_callers(id);
        }
        return;
    }
    State fresh = *exit;
    std::vector<Key> private_cells;
    fresh.mem.within(SYM, 31, [&](Key k, int size, PMap::Maybe c) {
        if (!c) return;
        // Only cells above the stack pointer mean something to the caller.
        for (Key n = 0; n < Key{1} << size; n++) {
            const E addr = (k + n) & ~SYM;
            const uint16_t off = ar.base_offset(addr).second;
            if (!ar.is_pure(addr) || (ar.is_stack_addr(addr) && !(off >= 2 && off < 0x8000))) private_cells.push_back(k + n);
        }
    });
    for (const Key k : private_cells) lose(fresh, k);
    if (func.summary == fresh) return;
    func.blurred = fresh.blurred;
    func.uncertain.clear();
    fresh.blurred.upper().each([&](Key k, int size, Content) {
        func.blurred.erase(k, size);
        for (Key n = 0; n < Key{1} << size; n++) func.uncertain.insert(k + n);
    });
    PMap constant;
    func.varying.clear();
    func.named.clear();
    fresh.mem.each([&](Key k, int size, Content c) {
        if (is_sym(k)) {
            for (Key n = 0; n < Key{1} << size; n++) func.varying.push_back({k + n, 0, c});
        } else if (c.kind != 0) {
            func.named.push_back({k, size, c});
        } else if (ar.number(c.id)) {
            constant.put(k, size, c);
        } else if (ar.is_pure(c.id) || ar.is_pure(ar.eval(c.id))) {
            func.varying.push_back({k, size, c});
        } else {
            func.named.push_back({k, size, c});
        }
    });
    // Keep the old map if it is equal, so that callers still share it.
    if (!(func.constant == constant)) func.constant = std::move(constant);
    func.summary = std::move(fresh);
    func.changed_at = walks;
    wake_callers(id);
}

// ----- Loops ----------------------------------------------------------------

std::map<ScopeId, FlatSet<ScopeId>> Analyzer::find_loops(FuncId id) const {
    const ScopeId entry = f[id].first();
    std::map<ScopeId, FxSet<ScopeId>> bodies;
    FxMap<ScopeId, bool> on_path;
    on_path.insert(entry, true);
    std::vector<std::pair<ScopeId, size_t>> stack{{entry, 0}};
    while (!stack.empty()) {
        auto& [s, i] = stack.back();
        if (i == sc[s].succ.size()) {
            on_path.insert(s, false);
            stack.pop_back();
            continue;
        }
        const ScopeId from = s, to = sc[s].succ[i++].to;
        const bool* state = on_path.get(to);
        if (!state) {
            on_path.insert(to, true);
            stack.emplace_back(to, 0);
        } else if (*state) {
            auto& body = bodies[to];
            body.insert(to);
            std::vector<ScopeId> todo{from};
            while (!todo.empty()) {
                const ScopeId x = todo.back();
                todo.pop_back();
                if (body.insert(x)) todo.insert(todo.end(), sc[x].parents.begin(), sc[x].parents.end());
            }
        }
    }
    std::map<ScopeId, FlatSet<ScopeId>> loops;
    for (const auto& [h, body] : bodies) {
        std::vector<ScopeId> items;
        for (const ScopeId s : body) items.push_back(s);
        loops.emplace(h, FlatSet<ScopeId>(std::move(items)));
    }
    return loops;
}

/// Look for loops whose values are all known. Returns whether the routine has to
/// be walked again.
bool Analyzer::accelerate(FuncId id) {
    auto loops = find_loops(id);
    const auto calls_loop = [&](ScopeId s) {
        for (const SiteId x : sc[s].sites) {
            for (const FuncId g : sites[x].callees) {
                if (f[g].has_loop) return true;
            }
        }
        return false;
    };
    f[id].has_loop = !loops.empty() || std::any_of(f[id].scopes.begin(), f[id].scopes.end(), calls_loop);
    bool again = false;
    for (auto& [h, body] : loops) {
        if (sc[h].loop && sc[h].loop->body == body) continue;
        auto lp = std::make_unique<Loop>();
        for (const ScopeId s : body) {
            for (const Instr& i : sc[s].instrs) lp->code.insert(i.loc);
        }
        lp->body = std::move(body);
        lp->runs = sc[h].loop ? sc[h].loop->runs : 0;
        sc[h].loop = std::move(lp);
        if (merge_parents(h)) rewalk(h);
        again = again || sc[h].loop->fixed;
    }
    if (again && f[id].resets < 6) {
        // Start over, so that nothing stays a symbol only because the loop had
        // not been run yet.
        f[id].resets++;
        reset(id);
        rewalk(f[id].first());
    }
    return !f[id].work.empty();
}

void Analyzer::reset(FuncId id) {
    for (const ScopeId s : f[id].scopes) {
        unwalk(s);
        sc[s].phi_regs = 0;
        sc[s].phi_cells = {};
        sc[s].merged.reset();
        sc[s].parents.clear();
        sc[s].entry.reset();
    }
    f[id].work.clear();
}

/// Execute the loop at `h` if its values are all known on entry.
void Analyzer::try_fixed_loop(ScopeId h, const std::vector<Incoming>& edges) {
    Loop& lp = *sc[h].loop;
    std::vector<Incoming> outside;
    for (const Incoming& e : edges) {
        if (!lp.body.contains(e.from)) outside.push_back(e);
    }
    if (outside.empty() || lp.runs >= 40) return;
    auto [st, conds] = merge(h, outside, false);
    if (lp.tried == st) return;
    lp.runs++;
    const auto old = std::exchange(lp.fixed, std::nullopt);
    const Spot where{sc[h].func, {sc[h].ctx, sc[h].loc}};
    if (auto r = run(sc[h].func, st, sc[h].loc, Stop{&lp.code, std::nullopt}, where, true)) {
        lp.fixed = Fixed{r->from, r->to, std::move(r->state), std::move(conds), r->iterations, r->stored_unknown};
    }
    lp.tried = std::move(st);
    for (const auto* x : {&old, &std::as_const(lp.fixed)}) {
        if (!*x) continue;
        const auto exit = std::find_if(lp.body.begin(), lp.body.end(), [&](ScopeId s) {
            return !sc[s].instrs.empty() && sc[s].instrs.back().loc == (*x)->from;
        });
        if (exit != lp.body.end()) rewalk(*exit);
    }
}

/// Replace the state on edges that leave a loop that was run in full.
void Analyzer::use_fixed_loops(Walk& w) {
    const Loop* best = nullptr;
    for (const ScopeId h : f[w.f].scopes) {
        const Loop* lp = sc[h].loop.get();
        if (!lp || !lp->fixed || lp->fixed->from != w.at || !lp->body.contains(w.sid)) continue;
        if (!best || best->body.size() < lp->body.size()) best = lp;
    }
    if (!best) return;
    for (Edge& e : w.edges) {
        if (sc[e.to].loc != best->fixed->to) continue;
        note_pointers(w, sc[w.sid].entry->mem, best->fixed->state.mem);
        e.state = best->fixed->state;
        enter_again(e.state, w.f, sc[e.to].ctx, sc[e.to].loc);
        e.conds = best->fixed->conds;
        e.dead = false;
    }
}

// ----- Execution ------------------------------------------------------------

/// Execute a call to a looping routine outright, if everything it depends on is
/// known. This is what makes `CopyData`-style helpers precise.
std::optional<State> Analyzer::run_call(SiteId site, const std::vector<FuncId>& callees, Back back) {
    Site& s = sites[site];
    const bool looping = callees.size() == 1 && f[callees[0]].has_loop && f[callees[0]].summary;
    if (looping && s.run && !s.run->outdated && s.run->tried == s.state) return s.run->result;
    s.run.reset();
    if (!looping) return std::nullopt;
    Func& g = f[callees[0]];
    if (s.failures >= 3 || (g.ran_in_vain >= 12 && g.ran * 4 < g.ran_in_vain)) return std::nullopt;
    const E to = back.next ? ar.k(addr_of(*back.next)) : back.to;
    std::optional<State> result;
    const Spot where{s.func, {sc[s.scope].ctx, s.loc}};
    bool stored_unknown = false;
    if (auto r = run(s.func, s.state, g.entry, Stop{nullptr, to}, where, false)) {
        result = std::move(r->state);
        stored_unknown = r->stored_unknown;
        g.ran++;
    } else {
        s.failures++;
        g.ran_in_vain++;
    }
    s.run = Site::Run{s.state, result, stored_unknown};
    return result;
}

std::optional<std::pair<PMap, PMap>> Analyzer::behind_pointers(const State& st) const {
    PMap cells = st.mem.upper();
    bool any = false;
    cells.each([&](Key k, int size, Content) {
        for (Key n = 0; n < Key{1} << size && !any; n++) any = is_loose(ar, k + n);
    });
    if (!any) return std::nullopt;
    return std::pair(std::move(cells), st.blurred.upper());
}

/// Whether a run that starts in `st` would find what an earlier one found.
bool Analyzer::applies(const Memo& m, const State& st, const std::optional<std::pair<PMap, PMap>>& pointers_now) const {
    for (Key r = 0; r < NREG; r++) {
        if ((read_at_once(r) || (m.trace.needed >> r & 1) != 0) && m.r[r] != st.r[r]) return false;
    }
    if (m.behind_pointers != pointers_now) return false;
    bool same = true;
    m.trace.found.each([&](Key k, int size, Content c) {
        if (!same) return;
        st.mem.within(k, size, [&](Key, int, PMap::Maybe now) { same = same && now.value_or(NOTHING) == c; });
    });
    if (!same || (st.blurred.empty() && m.trace.blurred.empty())) return same;
    m.trace.found.each([&](Key k, int size, Content) {
        for (Key n = 0; same && n < Key{1} << size; n++) {
            same = st.blurred.contains(k + n) == m.trace.blurred.contains(k + n);
        }
    });
    return same;
}

/// Execute from `at` for as long as every branch is decided.
/// `where` is the loop or the call that this is about.
std::optional<Analyzer::Ran> Analyzer::run(FuncId id, const State& st, Loc at, const Stop& stop, const Spot& where, bool loop) {
    // Most of memory has nothing to do with any one loop. So before doing it all
    // over again, see if this is a case that was executed before.
    Task task{id, at, 0, stop.returns.value_or(NOBODY)};
    if (stop.leaves) {
        for (const Loc l : *stop.leaves) task.code += (l + 1) * 0x9E37'79B9'7F4A'7C15ull;
    }
    // Somebody else may do the same. That counts for each of them.
    const auto note_code = [&](Memo& m) {
        if (!m.code || contains(m.noted, where)) return;
        m.noted.push_back(where);
        run_code[where].add(*m.code);
    };
    auto pointers_now = behind_pointers(st);
    auto& memos = done_before[task];
    for (size_t i = memos.size(); i-- > 0;) {
        if (!applies(memos[i], st, pointers_now)) continue;
        std::rotate(memos.begin() + static_cast<ptrdiff_t>(i), memos.begin() + static_cast<ptrdiff_t>(i) + 1, memos.end());
        Memo& m = memos.back();
        if (!m.to) return std::nullopt;
        note_code(m);
        Ran again{*m.from, *m.to, st, m.iterations, m.stored_unknown};
        for (Key r = 0; r < NREG; r++) {
            if (read_at_once(r) || ((m.trace.needed | m.trace.changed) >> r & 1) != 0) again.state.r[r] = m.result[r];
        }
        m.erased.each([&](Key k, int size, Content) {
            again.state.mem.erase(k, size);
            again.state.blurred.erase(k, size);
        });
        if (!again.state.blurred.empty()) {
            m.stored.each([&](Key k, int size, Content) { again.state.blurred.erase(k, size); });
        }
        again.state.mem.overlay(m.stored);
        again.state.blurred.overlay(m.blurred);
        name_readings(again.state, m.stored, m.readings, where, loop);
        return again;
    }
    Memo memo;
    memo.r = st.r;
    memo.behind_pointers = std::move(pointers_now);
    // This builds trees by the million, and few of them survive.
    ar.begin_trial();
    std::vector<E> roots;
    std::optional<Ran> r;
    std::vector<Block> changes, gone;
    std::vector<Key> written, blurred;
    {
        Log log;
        r = run_from(id, st, at, stop, log, memo.trace);
        if (r) {
            RunCode code;
            r->stored_unknown = note_run(log, code);
            if (!code.empty()) memo.code = std::make_shared<const RunCode>(std::move(code));
            note_code(memo);
            st.mem.diff(r->state.mem, [&](Key k, int size, auto, PMap::Maybe now) {
                if (!now) return gone.push_back({k, size, {}});
                if (!is_sym(k)) return changes.push_back({k, size, *now});
                for (Key n = 0; n < Key{1} << size; n++) changes.push_back({k + n, 0, *now});
            });
            for (const Key k : memo.trace.written) written.push_back(k);
            r->state.blurred.upper().each([&](Key k, int size, Content) {
                for (Key n = 0; n < Key{1} << size; n++) blurred.push_back(k + n);
            });
            for (const Key k : blurred) r->state.blurred.erase(k);
            const auto collect = [&] {
                roots.assign(r->state.r.begin(), r->state.r.end());
                for (const Block& b : changes) {
                    if (b.content.kind == 0) roots.push_back(b.content.id);
                    if (is_sym(b.key)) roots.push_back(b.key & ~SYM);
                }
            };
            collect();
            if (ar.has_readings()) {
                // Number those that are left by what they would be called otherwise, in
                // the order they were read.
                FxMap<E, E> names;
                FxMap<Node, uint32_t> count;
                FxMap<uint32_t, uint32_t> turns;
                std::vector<E> all = roots;
                for (const auto* keys : {&written, &blurred}) {
                    for (const Key k : *keys) {
                        if (is_sym(k)) all.push_back(k & ~SYM);
                    }
                }
                rename(readings_in(all, true), names, [&](const Node& plain, uint32_t when) {
                    const uint32_t turn = turns.get_or(when, [&] { return count.get_or(plain, [] { return 0u; })++; });
                    return ar.repeated(ar.at_of(when), TEMPORARY | (ar.is_own(when) ? OWN : 0) | turn);
                });
                const auto key = [&](Key k) { return is_sym(k) ? SYM | ar.eval(renamed(k & ~SYM, names)) : k; };
                for (Key x = 0; x < NREG; x++) {
                    const E e = renamed(r->state.r[x], names);
                    r->state.r[x] = read_at_once(x) ? ar.eval(e) : e;
                }
                for (Block& b : changes) {
                    b.key = key(b.key);
                    if (b.content.kind == 0) b.content.id = renamed(b.content.id, names);
                }
                for (Key& k : written) k = key(k);
                for (Key& k : blurred) k = key(k);
                collect();
                memo.readings = readings_in(roots, false);
            }
        }
    }
    const auto renumbered = ar.end_trial(roots);
    const auto remember = [&] {
        if (memos.size() >= 12) memos.erase(memos.begin());
        memo.trace.looked_at = {};
        memo.trace.written = {};
        memo.trace.stores = {};
        memos.push_back(std::move(memo));
    };
    if (!r) {
        remember();
        return r;
    }
    const auto now = [&](E e) {
        const E* to = renumbered.get(e);
        return to ? *to : e;
    };
    for (E& e : r->state.r) e = now(e);
    for (E& e : memo.readings) e = now(e);
    for (const Key k : blurred) {
        // An address that did not survive is nowhere in the result.
        const Key now_at = SYM | now(k & ~SYM);
        if (now_at != k || (k & ~SYM) < ar.len()) r->state.blurred.insert(now_at, {1, 0});
    }
    PMap mem = st.mem;
    for (const Block& b : gone) mem.erase(b.key, b.size);
    for (const Block& b : changes) {
        const Key k = is_sym(b.key) ? SYM | now(b.key & ~SYM) : b.key;
        mem.put(k, b.size, b.content.kind == 0 ? Content{0, now(b.content.id)} : b.content);
    }
    r->state.mem = std::move(mem);
    memo.from = r->from;
    memo.to = r->to;
    memo.iterations = r->iterations;
    memo.stored_unknown = r->stored_unknown;
    memo.result = r->state.r;
    for (const Key k : written) {
        const Key now_at = is_sym(k) ? SYM | now(k & ~SYM) : k;
        // An address that did not survive is nowhere in the result.
        if (is_sym(k) && (k & ~SYM) >= ar.len() && now_at == k) continue;
        if (const auto c = r->state.mem.get(now_at)) {
            memo.stored.insert(now_at, *c);
        } else {
            memo.erased.insert(now_at, {1, 0});
        }
        if (r->state.blurred.contains(now_at)) memo.blurred.insert(now_at, {1, 0});
    }
    r->state.blurred.diff(st.blurred, [&](Key k, int size, PMap::Maybe yes, PMap::Maybe before) {
        if (yes && !before) memo.blurred.put(k, size, *yes);
    });
    name_readings(r->state, memo.stored, memo.readings, where, loop);
    remember();
    return r;
}

/// What was read, out of all that some trees consist of, the oldest first: either in the
/// run that has just ended, or what has a temporary name.
std::vector<E> Analyzer::readings_in(const std::vector<E>& roots, bool running) const {
    std::vector<E> out, todo = roots;
    FxSet<E> seen;
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        if (!seen.insert(e)) continue;
        const Node n = ar.node(e);
        const int count = n.op == Op::Vol ? 1 : arity(n.op);
        if (count >= 1) todo.push_back(n.a);
        if (count >= 2) todo.push_back(n.b);
        if (count >= 3 || n.op == Op::Long) todo.push_back(n.c);
        if (n.op != Op::Hw && n.op != Op::Load && n.op != Op::Vol) continue;
        const uint32_t when = n.op == Op::Hw ? n.b : n.c;
        if (running ? Arena::is_running(when) : !Arena::is_running(when) && (ar.number_of(when) & TEMPORARY) != 0) out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [&](E x, E y) {
        if (!running) return x < y;  // a tree is always younger than its parts
        const Node a = ar.node(x), b = ar.node(y);
        return std::pair(a.op == Op::Hw ? a.b : a.c, x) < std::pair(b.op == Op::Hw ? b.b : b.c, y);
    });
    return out;
}

/// A tree with other names for readings.
E Analyzer::renamed(E e, FxMap<E, E>& names) {
    auto inside = [&](E, const Node& n) -> std::optional<E> {
        if (n.op != Op::Long) return std::nullopt;
        const E full = renamed(n.c, names);
        return ar.sym(Op::Long, n.a, n.b, full);
    };
    return ar.fill(e, names, inside);
}

/// Give each of these readings the name that `when(plain, old)` returns. `plain` is what it
/// would be called if the instruction had read only once.
template <class F>
void Analyzer::rename(const std::vector<E>& readings, FxMap<E, E>& names, F when) {
    for (const E e : readings) {
        Node n = ar.node(e);
        if (n.op != Op::Hw) n.a = renamed(n.a, names);
        if (n.op == Op::Load) n.b = renamed(n.b, names);
        Node plain = n;
        if (n.op != Op::Hw) plain.a = ar.eval(n.a);
        if (n.op == Op::Load) plain.b = ar.eval(n.b);
        uint32_t& mine = n.op == Op::Hw ? n.b : n.c;
        (n.op == Op::Hw ? plain.b : plain.c) = ar.at_of(mine);
        mine = when(plain, mine);
        names.insert(e, n.op == Op::Load ? ar.make_load(n.a, n.b, n.c) : ar.sym(n.op, n.a, n.b, n.c));
    }
}

/// Give what was read in a run its final names. What the loop itself read for the first
/// time is called what it is called when the loop is walked. For anything else that name
/// can be taken: by another turn, or by another call of the same routine.
void Analyzer::name_readings(State& st, const PMap& stored, const std::vector<E>& readings, const Spot& where, bool loop) {
    if (readings.empty()) return;
    const uint32_t id = run_ids.get_or({where, loop ? 1u : 0u}, [&] { return static_cast<uint32_t>(run_ids.size()); });
    const auto& [func, place] = where;
    FxMap<E, E> names;
    rename(readings, names, [&](const Node& plain, uint32_t when) {
        const Loc at = ar.at_of(when);
        const uint32_t turn = ar.number_of(when) & ~(TEMPORARY | OWN);
        const bool own = loop && (ar.number_of(when) & OWN) != 0;
        if (own && turn == 0) return ar.in_copy(at, place.first);
        return ar.repeated(at, reading_numbers.get_or({plain, {id, turn}}, [&] {
            const bool taken = own || f[func].owner.contains({place.first, at}) || f[func].owner.contains({0, at});
            uint32_t& next = same_name.get_or(plain, [&] { return taken ? 1u : 0u; });
            return next++;
        }));
    });
    for (Key r = 0; r < NREG; r++) {
        const E e = renamed(st.r[r], names);
        st.r[r] = read_at_once(r) ? ar.eval(e) : e;
    }
    stored.each([&](Key k, int size, Content c) {
        const Content now = c.kind == 0 ? Content{0, renamed(c.id, names)} : c;
        if (!is_sym(k)) return st.mem.put(k, size, now);
        for (Key n = 0; n < Key{1} << size; n++) {
            const Key to = SYM | ar.eval(renamed((k + n) & ~SYM, names));
            const bool blurred = st.blurred.contains(k + n);
            st.mem.erase(k + n);
            st.blurred.erase(k + n);
            st.mem.insert(to, now);
            if (blurred) st.blurred.insert(to, {1, 0});
        }
    });
}

/// Whether the code from `from` to the jump at `to` leaves the same behind no matter how
/// often it has run before, because it stores nothing and starts from nothing that it
/// changes. Most loops that wait are like that.
bool Analyzer::same_every_round(const State& st, Loc from, Loc to) {
    uint32_t needed = 0, changed = 0;
    for (Loc at = from; at < to;) {
        const auto i = fetch(st, at);
        if (!i || i->flow().kind != Flow::Next || i->is_pop() || stores_to_memory(*i)) return false;
        const auto [in, out] = registers_of(*i);
        needed |= in & ~changed;
        changed |= out;
        at = beside(at, i->next_addr(), st.bank(ar));
        if (at > to) return false;
    }
    return (needed & changed) == 0;
}

/// The same question, answered by trying. `st` is the state before the jump at `to`, and
/// the round before that began at `last`. If another round leaves the same behind, except
/// that what it read from the hardware has other names, then so does any number of them.
bool Analyzer::one_more_is_the_same(FuncId id, const State& st, Loc from, Loc to, const Visit& last, Trace& trace,
                                    int depth) {
    constexpr size_t MAX_CHANGES = 256;
    if (depth >= 4) return false;
    const uint32_t first = last.readings, second = ar.readings(), count = second - first;
    FxSet<Key> keys;
    for (size_t n = last.stores; n < trace.stores.size(); n++) keys.insert(trace.stores[n]);
    Log log;
    const auto next = run_from(id, st, from, Stop{nullptr, std::nullopt, to}, log, trace, depth + 1);
    if (!next || next->from != to || next->to != to || ar.readings() - second != count) return false;
    if (!(st.blurred == next->state.blurred)) return false;
    st.mem.diff(next->state.mem, [&](Key k, int size, auto, auto) {
        for (Key n = 0; n < Key{1} << size && keys.size() <= MAX_CHANGES; n++) keys.insert(k + n);
    });
    if (keys.size() > MAX_CHANGES) return false;
    std::vector<E> roots(st.r.begin(), st.r.end());
    for (const Key k : keys) {
        const auto a = st.mem.get(k), b = next->state.mem.get(k);
        if (!a && !b) continue;  // a return address that was popped again
        if (!a || !b || a->kind != b->kind || (a->kind != 0 && !(*a == *b))) return false;
        if (a->kind == 0) roots.push_back(a->id);
    }
    bool matches = true;
    FxMap<E, E> names;
    rename(readings_in(roots, true), names, [&](const Node&, uint32_t when) {
        if (Arena::index_of(when) < first) return when;
        const auto later = ar.later_reading(when, count);
        matches = matches && later;
        return later.value_or(when);
    });
    const auto same = [&](E a, E b) {
        const E e = renamed(a, names);
        return e == b || ar.eval(e) == ar.eval(b);
    };
    for (Key r = 0; r < NREG && matches; r++) matches = same(st.r[r], next->state.r[r]);
    for (const Key k : keys) {
        if (!matches) break;
        const auto a = st.mem.get(k);
        if (a && a->kind == 0) matches = same(a->id, next->state.mem.get(k)->id);
    }
    return matches;
}

std::optional<Analyzer::Ran> Analyzer::run_from(FuncId id, State st, Loc at, const Stop& stop, Log& log,
                                                Trace& trace, int depth) {
    const Loc start = at;
    FxMap<std::pair<Loc, uint32_t>, Visit> visits;
    /// Where each call returns to.
    std::vector<std::pair<E, Loc>> stack;
    uint32_t iterations = 0;
    std::optional<std::pair<Loc, State>> checkpoint;
    uint32_t backs = 0, limit = 1;
    for (size_t steps = 0; steps < opt.run_cap; steps++) {
        if (stop.before && at == *stop.before && stack.empty() && steps != 0) return Ran{at, at, std::move(st), iterations};
        // What was known before does not have to hold here.
        if (steps != 0 && reentries.contains(at)) return std::nullopt;
        if (at == start && stack.empty()) iterations++;
        visits.insert({at, static_cast<uint32_t>(stack.size())}, {ar.readings(), trace.stores.size()});
        const auto i = fetch(st, at, &trace);
        if (!i) return std::nullopt;
        const auto [in, out] = registers_of(*i);
        trace.needed |= in & ~trace.changed;
        trace.changed |= out;
        const Flow flow = i->flow();
        const Loc next = beside(at, i->next_addr(), st.bank(ar));
        Env here = env(id, NOBODY, at, log);
        here.trace = &trace;
        here.executing = true;
        here.own = stack.empty();
        // Whether a condition holds, if that is known.
        std::optional<bool> taken;
        E test = 0;
        if (flow.conditional()) {
            const auto [e, want] = st.condition(ar, flow.cond);
            test = e;
            if (const auto v = ar.as_const(e)) taken = (*v == 1) == want;
        }
        std::optional<Loc> to = next;
        bool calls = false, returns = false;
        switch (flow.kind) {
            case Flow::Illegal: return std::nullopt;
            case Flow::Next:
                st.exec(here, *i);
                // What was in that bank would be lost here. If it is selected again, only the
                // summary of a routine tells what is still there.
                if (log.left_bank) return std::nullopt;
                if (is_banked(at)) {
                    const auto b = st.bank(ar);
                    if (!b) return std::nullopt;
                    to = loc(*b, i->next_addr());
                }
                break;
            case Flow::Jump: to = land(at, st, flow.to); break;
            case Flow::JumpIf:
                if (!taken) {
                    // Polling a hardware register: it ends at some point. How many rounds
                    // that takes must not matter.
                    const auto back = land(at, st, flow.to);
                    if (!back || *back >= at || at - *back > 8) return std::nullopt;
                    for (const E s : ar.symbols(test)) {
                        const Node n = ar.node(s);
                        if (n.op != Op::Hw || ar.at_of(n.b) < *back || ar.at_of(n.b) >= at) return std::nullopt;
                    }
                    if (!same_every_round(st, *back, at)) {
                        const Visit* last = visits.get({*back, static_cast<uint32_t>(stack.size())});
                        if (!last || !one_more_is_the_same(id, st, *back, at, Visit(*last), trace, depth)) return std::nullopt;
                    }
                } else if (*taken) {
                    to = land(at, st, flow.to);
                }
                break;
            case Flow::Call: calls = true; break;
            case Flow::CallIf:
                if (!taken) return std::nullopt;
                calls = *taken;
                break;
            case Flow::Reti: st.r[reg::IME] = ar.k(1); [[fallthrough]];
            case Flow::Ret: returns = true; break;
            case Flow::RetIf:
                if (!taken) return std::nullopt;
                returns = *taken;
                break;
            case Flow::JumpHl: {
                const auto a = ar.as_const(st.value(ar, 2));
                if (!a) return std::nullopt;
                to = land(at, st, *a);
                break;
            }
        }
        if (calls) {
            const uint16_t back = addr_of(next);
            const E hi = ar.k(back >> 8);
            const E lo = ar.k(back & 0xFF);
            st.push(here, hi, lo);
            note_stack(st);
            stack.emplace_back(ar.k(back), next);
            to = land(at, st, flow.to);
        }
        bool done = false;
        if (returns) {
            const auto own = log.touched_return;
            const E v = ar.eval(st.pop(here));
            if (!stack.empty()) {
                const auto [want, caller] = stack.back();
                stack.pop_back();
                const auto a = ar.as_const(v);
                if (v != want || !a) return std::nullopt;
                to = version_of(caller) != 0 ? std::optional(caller) : land(at, st, *a);
            } else if (stop.returns) {
                if (v != *stop.returns) return std::nullopt;
                log.touched_return = own;
                done = true;
            } else if (stop.leaves) {
                const Node n = ar.node(v);
                if (n.op != Op::In || n.b != KEY_RET) return std::nullopt;
                log.touched_return = own;
                to = EXIT;
                done = true;
            } else {
                const auto a = ar.as_const(v);
                if (!a) return std::nullopt;
                to = land(at, st, *a);
                done = true;
            }
        }
        if (!to) return std::nullopt;
        if (stop.leaves && stack.empty() && !stop.leaves->contains(*to)) done = true;
        if (log.touched_return || log.wild.size() > 512) return std::nullopt;
        // Every round looks at the counters again, so keep their values.
        if (done || *to <= at) {
            for (Key r = 0; r < NREG; r++) {
                if ((trace.changed >> r & 1) == 0) continue;
                if (const auto v = ar.number(st.r[r])) st.r[r] = ar.k(*v);
            }
        }
        if (done) return Ran{at, *to, std::move(st), iterations};
        if (*to <= at) {
            // Waiting for something that never changes? Compare against a
            // checkpoint taken at exponentially growing distances.
            if (checkpoint && checkpoint->first == *to && checkpoint->second == st) return std::nullopt;
            if (++backs == limit) {
                limit *= 2;
                checkpoint.emplace(*to, st);
            }
        }
        at = *to;
    }
    return std::nullopt;
}

/// So many neighboring cells with the same number are no code: something fills memory.
constexpr size_t MAX_ALIKE = 16;

void Analyzer::RunCode::add(const RunCode& more) {
    numbers.insert_all(more.numbers);
    values.insert_all(more.values);
    moved.insert_all(more.moved);
    unknown.insert_all(more.unknown);
    cleared.insert_all(more.cleared);
}

/// Remember the numbers that a run stored, and in `code` what it left in cells that can hold
/// code. Returns whether it stored anything else than numbers.
bool Analyzer::note_run(const Log& log, RunCode& code) {
    bool unknown = !log.wild_values.empty();
    const auto last = FxMap<Key, E>::collect(log.writes);
    for (const auto& [k, e] : last) {
        const auto v = ar.number(e);
        if (!v) {
            unknown = true;
            if (!is_mem(k) || !can_hold_code(k & 0xFFFF)) continue;
            // Trees that the run has made are gone afterwards.
            const E now = ar.eval(e);
            if (!ar.made_on_trial(e)) code.values.insert({k, e});
            else if (!ar.made_on_trial(now)) code.values.insert({k, now});
            else if (const auto from = content_of(ar.node(now))) code.moved.insert({k, *from});
            else code.unknown.insert(k);
            continue;
        }
        const E* above = last.get(k + 1);
        if (const auto hi = above ? ar.number(*above) : std::nullopt) {
            const uint16_t word = static_cast<uint16_t>(*hi << 8 | *v);
            if (word != 0) {
                auto& seen = run_words[k];
                if (seen.size() < MAX_RUN_WORDS && !contains(seen, word)) seen.push_back(word);
            }
        }
        auto& seen = run_writes[k];
        const uint8_t byte = static_cast<uint8_t>(*v);
        if (!contains(seen, byte)) seen.push_back(byte);
    }
    // The same for code in RAM, without what only fills memory: many times the same number, or a
    // few zeros with nothing else around them.
    std::vector<std::pair<Key, uint8_t>> cells;
    for (const auto& [k, e] : last) {
        const auto v = is_mem(k) && can_hold_code(k & 0xFFFF) ? ar.number(e) : std::nullopt;
        if (v) cells.emplace_back(k, static_cast<uint8_t>(*v));
    }
    std::sort(cells.begin(), cells.end());
    // Code that is put together in cleared memory: what is still zero is not filled in yet. But a
    // zero that is stored there right after the byte next to it is a part of what is copied.
    FxSet<Key> were_zero, built, copied_zero;
    std::optional<Key> before;
    for (const auto& [k, e] : log.writes) {
        const auto v = ar.number(e);
        const bool goes_on = before && (*before + 1 == k || *before == k + 1);
        before = v && (v != 0 || goes_on) ? std::optional(k) : std::nullopt;
        if (v == 0) {
            were_zero.insert(k);
            if (goes_on) copied_zero.insert(k);
            else copied_zero.erase(k);
        } else if (were_zero.contains(k)) {
            built.insert(k);
        }
    }
    const auto joined = [&](size_t n) { return n > 0 && n < cells.size() && cells[n - 1].first + 1 == cells[n].first; };
    for (size_t from = 0, to = 0; from < cells.size(); from = to) {
        const uint8_t v = cells[from].second;
        for (to = from + 1; joined(to) && cells[to].second == v;) to++;
        if (to - from >= MAX_ALIKE) {
            // What was copied can end with zeros. The first two can be the operand of the last instruction.
            for (size_t n = from; joined(from) && n < from + 2; n++) {
                if (copied_zero.contains(cells[n].first)) code.numbers.insert({cells[n].first, v});
            }
            continue;
        }
        if (v == 0 && !joined(from) && !joined(to)) continue;
        if (v == 0 && ((joined(from) && built.contains(cells[from - 1].first)) || (joined(to) && built.contains(cells[to].first)))) {
            for (size_t n = from; n < to; n++) {
                const Key k = cells[n].first;
                if (copied_zero.contains(k)) code.numbers.insert({k, v});
                else code.cleared.insert(k);
            }
            continue;
        }
        for (size_t n = from; n < to; n++) code.numbers.insert({cells[n].first, v});
    }
    if (!code.numbers.empty() && copied_cells <= MAX_COPIED) {
        std::vector<std::pair<uint16_t, int16_t>> all;
        for (const auto& [k, e] : last) {
            if (!is_mem(k) || !can_hold_code(k & 0xFFFF) || leads.banks.switched(k)) continue;
            const auto v = ar.number(e);
            all.emplace_back(static_cast<uint16_t>(k), v ? static_cast<int16_t>(*v & 0xFF) : int16_t{-1});
        }
        std::sort(all.begin(), all.end());
        const size_t n = all.size();
        if (copied.insert(std::move(all)).second) copied_cells += n;
    }
    return unknown;
}

/// Whether `byte` can be at `at` when `version` is the code there.
bool Analyzer::goes_with(const Version& version, uint16_t at, uint8_t byte) const {
    return version.at == 0 || (can_be_together(version.at, version.first(), at, byte) &&
                               can_be_together(version.last_at(), version.last(), at, byte));
}

/// Whether `x` can be at `a` in RAM while `y` is at `b`. If both were copied there, one of the
/// copies was the last one, and has left nothing of the other where it stored something itself.
bool Analyzer::can_be_together(uint16_t a, uint8_t x, uint16_t b, uint8_t y) const {
    if (copied_cells > MAX_COPIED || leads.banks.switched(a) || leads.banks.switched(b)) return true;
    const auto alone = [&](uint16_t at, uint8_t v) {
        const RamByte* known = stored_in(at);
        return !known || contains(known->alone, v) || contains(known->guessed, v);
    };
    if (alone(a, x) || alone(b, y)) return true;
    bool some_x = false, some_y = false;
    for (const auto& run : copied) {
        const auto at = [&](uint16_t to) -> std::optional<int16_t> {
            const auto i = std::lower_bound(run.begin(), run.end(), std::pair(to, int16_t{-1}));
            return i != run.end() && i->first == to ? std::optional(i->second) : std::nullopt;
        };
        const auto here = at(a), there = at(b);
        if (here == x && (!there || there == y)) return true;
        if (there == y && !here) return true;
        some_x = some_x || here == x;
        some_y = some_y || there == y;
    }
    // Where one of them comes from is not known.
    return !some_x || !some_y;
}

// ----- Between passes -------------------------------------------------------

/// Forget scopes that nothing leads to any more, and routines that are only ever
/// inlined.
void Analyzer::sweep() {
    while (true) {
        bool changed = false;
        for (FuncId id = 0; id < f.size(); id++) {
            if (f[id].kind.tag == Kind::Routine && !f[id].retired && f[id].callers.empty()) {
                reset(id);
                f[id].retired = true;
                f[id].summary.reset();
                changed = true;
                continue;
            }
            if (f[id].retired) continue;
            FxSet<ScopeId> seen;
            std::vector<ScopeId> todo{f[id].first(), f[id].exit};
            while (!todo.empty()) {
                const ScopeId s = todo.back();
                todo.pop_back();
                if (!seen.insert(s)) continue;
                for (const Edge& e : sc[s].succ) todo.push_back(e.to);
            }
            for (const ScopeId s : f[id].scopes) {
                if (seen.contains(s) || !sc[s].entry) continue;
                sc[s].entry.reset();
                unwalk(s);
                sc[s].parents.clear();
                changed = true;
            }
        }
        if (!changed) break;
        settle();
    }
}

std::vector<ScopeId> Analyzer::live_scopes() const {
    std::vector<ScopeId> out;
    for (ScopeId s = 0; s < sc.size(); s++) {
        if (sc[s].entry && sc[s].loc != EXIT) out.push_back(s);
    }
    return out;
}

/// The scopes whose stores through pointers are all known from executing them: those of a
/// loop that was run, and those of a routine that is run at each call.
FxSet<ScopeId> Analyzer::executed_in_full() const {
    FxSet<ScopeId> done;
    for (const ScopeId h : live_scopes()) {
        const Loop* lp = sc[h].loop.get();
        if (!lp || !lp->fixed || lp->fixed->stored_unknown) continue;
        for (const ScopeId s : lp->body) done.insert(s);
    }
    // A routine that is only called from such code is part of it.
    for (bool more = true; more;) {
        more = false;
        for (const Func& x : f) {
            if (x.retired || x.kind.tag != Kind::Routine || x.callers.empty() || done.contains(x.first())) continue;
            const bool all = std::all_of(x.callers.begin(), x.callers.end(), [&](SiteId id) {
                const Site& site = sites[id];
                return done.contains(site.scope) || (site.run && site.run->result && !site.run->stored_unknown);
            });
            if (!all) continue;
            for (const ScopeId s : x.scopes) done.insert(s);
            more = true;
        }
    }
    return done;
}

/// The parts of what a pointer can reach that say nothing about a single cell: all of it if a
/// whole byte of the address or more is unknown, also if that is the high one or if a few values
/// of it are ruled out by comparisons, and long stretches if they are all filled with the same
/// number.
static Ranges only_in_general(const Ranges& reach, bool number) {
    constexpr uint32_t PAGE = 0x100, RULED_OUT = 0x10, MANY_PAGES = 0x40;
    if (reach.size() >= PAGE - RULED_OUT) return reach;
    Ranges out;
    std::array<uint32_t, PAGE> pages{};
    for (const auto& r : reach.runs()) {
        for (uint32_t a = std::max<uint32_t>(r.first, 0x8000); a <= r.last; a++) pages[a % PAGE]++;
    }
    for (const auto& r : reach.runs()) {
        const bool fills = number && r.size() >= MAX_ALIKE;
        for (uint32_t a = std::max<uint32_t>(r.first, 0x8000); a <= r.last; a++) {
            if (fills || pages[a % PAGE] >= MANY_PAGES) out.add(static_cast<uint16_t>(a), static_cast<uint16_t>(a));
        }
    }
    return out;
}

/// The numbers that `e` can be, if it is one or what the callers of a routine hand over in a
/// register. Nothing if it can be anything else. With `guessed`, calls that are not certain are
/// left out and listed there, if there are others.
std::optional<std::vector<uint8_t>> Analyzer::handed_numbers(E e, std::vector<SiteId>* guessed) const {
    std::vector<uint8_t> out;
    FxSet<E> seen;
    std::vector<E> todo{e};
    while (!todo.empty()) {
        const E x = ar.eval(todo.back());
        todo.pop_back();
        if (!seen.insert(x)) continue;
        if (const auto v = ar.number(x)) {
            out.push_back(static_cast<uint8_t>(*v));
            continue;
        }
        const Node n = ar.node(x);
        if (n.op != Op::In || n.b >= NREG || f[n.a].kind.tag != Kind::Routine || f[n.a].callers.empty()) return std::nullopt;
        const auto& callers = f[n.a].callers;
        const auto is_real = [&](SiteId s) { return real.contains(sites[s].scope); };
        const bool some = guessed && std::any_of(callers.begin(), callers.end(), is_real);
        for (const SiteId s : callers) {
            if (some && !is_real(s)) guessed->push_back(s);
            else todo.push_back(sites[s].state.r[n.b]);
        }
    }
    sort_unique(out);
    return out;
}

/// The stores that put the same into many cells in a row, as a loop does that fills memory.
static std::set<std::pair<Key, E>> fills(const std::vector<std::pair<Key, E>>& writes) {
    std::set<std::pair<Key, E>> out;
    if (writes.size() < MAX_ALIKE) return out;
    std::vector<std::pair<E, Key>> sorted;
    for (const auto& [k, e] : writes) {
        if (is_mem(k)) sorted.emplace_back(e, k);
    }
    sort_unique(sorted);
    for (size_t from = 0; from < sorted.size();) {
        size_t to = from + 1;
        while (to < sorted.size() && sorted[to].first == sorted[from].first && sorted[to].second == sorted[to - 1].second + 1) to++;
        for (size_t i = from; to - from >= MAX_ALIKE && i < to; i++) out.emplace(sorted[i].second, sorted[i].first);
        from = to;
    }
    return out;
}

/// Whether some of these addresses are in ROM or in the echo of the RAM. Nobody stores anything
/// there on purpose when others are in RAM, so not all of them are real: most often a table was
/// read past its end.
static bool has_false_addresses(const Ranges& reach) {
    const auto& runs = reach.runs();
    return std::any_of(runs.begin(), runs.end(), [](const auto& r) { return r.first < 0x8000 || (r.first < 0xFE00 && r.last >= 0xE000); });
}

/// The code that is certain if nothing else is ever in RAM than what is followed there. A store in
/// other code does not speak against code in RAM. Whether that is certain makes no difference here:
/// a store that is only reached behind a call of it would otherwise count as long as it does not.
FxSet<ScopeId> Analyzer::find_real() const {
    const auto by_guess = [&](ScopeId s, Loc from, Loc to) {
        for (const JumpId id : sc[s].jumps) {
            const Jump& j = jumps[id];
            const auto t = j.targets.find(to);
            if (j.loc != from || t == j.targets.end()) continue;
            if (j.kind != JumpKind::Code) return t->second == Proof::Guess;
            const Version& version = versions[version_of(to)];
            const auto known = ram_code.find(version.last_at());
            return known != ram_code.end() && contains(known->second.guessed, version.last());
        }
        return false;
    };
    FxSet<ScopeId> out;
    std::vector<ScopeId> todo;
    for (const Func& x : f) {
        if (x.kind.tag != Kind::Routine && !x.retired && !x.guess) todo.push_back(x.first());
    }
    while (!todo.empty()) {
        const ScopeId s = todo.back();
        todo.pop_back();
        const Scope& x = sc[s];
        if (!x.entry || x.loc == EXIT || !out.insert(s)) continue;
        for (const Edge& e : x.succ) {
            if (!e.dead && !by_guess(s, e.from, sc[e.to].loc)) todo.push_back(e.to);
        }
        for (const SiteId site : x.sites) {
            for (const FuncId g : sites[site].callees) {
                if (!by_guess(s, sites[site].loc, f[g].entry)) todo.push_back(f[g].first());
            }
        }
    }
    return out;
}

/// What is stored in each byte of RAM that could be code. A store through a pointer counts if it
/// is known well enough where that leads. Of the others the listing says that it takes them to
/// miss the code (`passed_by`). First this is about the stores that are certain, and then, with
/// what these have put there as `sure`, about all of them.
Analyzer::StoredCode Analyzer::stored_code(const StoredCode* sure, const FxSet<ScopeId>& counted) const {
    struct Bytes {
        /// By a loop that copies, by a loop that only fills memory, and by itself.
        std::vector<uint8_t> copied, filled, stored;
        /// The cells whose content is moved here.
        std::set<uint16_t> moved;
    };
    StoredCode found;
    auto& out = found.bytes;
    std::map<uint16_t, Bytes> seen;
    const auto add = [](std::vector<uint8_t>& to, uint8_t v) {
        if (v == 0 || contains(to, v)) return false;
        to.push_back(v);
        return true;
    };
    // A guess stores `v` there, or something that is no number.
    const auto blame = [&](uint16_t a, std::optional<uint8_t> v, const Guessers& who) {
        const auto x = sure->bytes.find(a);
        const bool same = v && x != sure->bytes.end() &&
                          (contains(x->second.numbers, *v) || (*v == 0 && (x->second.zero || x->second.cleared)));
        if (!same) found.guessers[a].add(who);
    };
    // Those runs whose code is still there, and whether that is real.
    std::map<Spot, bool> runs;
    FxSet<Loc> places;
    for (const auto& [at, _] : run_code) places.insert(at.second.second);
    for (const ScopeId s : live_scopes()) {
        const auto look = [&](Loc at) {
            if (!places.contains(at)) return;
            const Spot here{sc[s].func, {sc[s].ctx, at}};
            if (run_code.contains(here)) runs[here] |= counted.contains(s);
        };
        look(sc[s].loc);
        for (const Instr& i : sc[s].instrs) look(i.loc);
    }
    for (const auto& [k, vals] : run_writes) {
        const uint16_t a = static_cast<uint16_t>(k);
        if (!can_hold_code(a)) continue;
        out[a];
        for (const uint8_t v : vals) add(seen[a].filled, v);
    }
    // `who` is given if it is a guess.
    const auto store = [&](uint16_t a, E e, const Guessers* who, bool by_pointer_too = false) {
        std::vector<SiteId> guessed;
        auto numbers = handed_numbers(e, &guessed);
        if (sure && !guessed.empty()) {
            for (const SiteId s : guessed) {
                const auto handed = handed_numbers(sites[s].state.r[ar.node(ar.eval(e)).b]);
                const Guessers here{{}, {sites[s].loc}};
                if (!handed) blame(a, std::nullopt, here);
                for (const uint8_t v : handed.value_or(std::vector<uint8_t>{})) blame(a, v, here);
            }
            numbers = handed_numbers(e);
        }
        if (numbers) {
            for (const uint8_t v : *numbers) {
                add(seen[a].stored, v);
                if (v == 0) (by_pointer_too ? out[a].cleared : out[a].zero) = true;
                if (who) blame(a, v, *who);
            }
            return;
        }
        if (const auto from = content_of(ar.node(ar.eval(e)))) {
            out[a];
            if (*from == a) return;
            seen[a].moved.insert(*from);
        } else {
            out[a].more = true;
        }
        if (who) blame(a, std::nullopt, *who);
    };
    for (const auto& [from, counts] : runs) {
        const RunCode& run = run_code.at(from);
        const bool guess = !counts;
        if (guess && !sure) continue;
        const Guessers here{{}, {from.second.second}};
        const Guessers* who = guess ? &here : nullptr;
        for (const auto& [k, v] : run.numbers) {
            const uint16_t a = static_cast<uint16_t>(k);
            add(seen[a].copied, v);
            if (v == 0 && !contains(out[a].numbers, uint8_t{0})) out[a].numbers.push_back(0);
            if (who) blame(a, v, here);
        }
        for (const Key k : run.cleared) {
            out[static_cast<uint16_t>(k)].cleared = true;
            if (who) blame(static_cast<uint16_t>(k), uint8_t{0}, here);
        }
        for (const auto& [k, e] : run.values) store(static_cast<uint16_t>(k), e, who);
        for (const auto& [k, cell] : run.moved) {
            const uint16_t a = static_cast<uint16_t>(k);
            out[a];
            if (cell == a) continue;
            seen[a].moved.insert(cell);
            if (who) blame(a, std::nullopt, here);
        }
        for (const Key k : run.unknown) {
            out[static_cast<uint16_t>(k)].more = true;
            if (who) blame(static_cast<uint16_t>(k), std::nullopt, here);
        }
    }
    /// A store through a pointer to these cells.
    struct Hit {
        std::vector<uint16_t> cells;
        E value;
        /// If it is a guess.
        std::optional<Guessers> who = std::nullopt;
    };
    const auto hit = [&](const Hit& x) {
        for (const uint16_t a : x.cells) {
            store(a, x.value, x.who ? &*x.who : nullptr, true);
            auto& vals = found.aimed[plain_cell(a)];
            const E e = ar.eval(x.value);
            if (!contains(vals, e)) vals.push_back(e);
        }
    };
    // Where the address `addr` comes from if it is the operand of an instruction in RAM.
    const auto own_operand = [&](ScopeId s, E addr) {
        std::vector<uint16_t> cells;
        for (const auto& [n, operand] : sc[s].computed) {
            const Instr& i = sc[s].instrs[n];
            if (i.op != 0xE0 && i.op != 0xEA && i.op != 0x08) continue;
            const E page = ar.k(0xFF);
            const E to = ar.eval(i.op == 0xE0 ? ar.make(Op::Concat, page, operand) : operand);
            if (to != addr) continue;
            for (uint16_t k = 1; k < i.len; k++) cells.push_back(static_cast<uint16_t>(i.addr() + k));
        }
        return cells;
    };
    std::vector<std::pair<std::vector<uint16_t>, Hit>> by_itself;
    /// Stores with addresses that are not all real.
    struct Doubtful {
        ScopeId scope;
        E addr, value;
        std::vector<Key> cells;
        std::optional<Guessers> who;
    };
    std::vector<Doubtful> doubtful;
    const auto misses_these = [&](ScopeId s, E addr, const PMap& cells) {
        for (const auto& [at, to] : sc[s].wild) {
            if (to == addr && !cells.empty()) found.passed_by[at].overlay(cells);
        }
    };
    const auto executed = executed_in_full();
    for (const ScopeId s : live_scopes()) {
        const bool guess = !counted.contains(s);
        if (executed.contains(s) || (guess && !sure)) continue;
        const Guessers mine{{s}, {}};
        const auto filled = fills(sc[s].writes);
        for (const auto& [k, e] : sc[s].writes) {
            if (is_mem(k) && can_hold_code(k & 0xFFFF) && !filled.contains({k, e})) store(static_cast<uint16_t>(k), e, guess ? &mine : nullptr);
        }
        for (const auto& [addr, e] : sc[s].wild_values) {
            const Pointer* p = pointers.get({s, addr});
            if (!p || !p->narrow || p->only) continue;
            const Ranges missed = only_in_general(p->reach, handed_numbers(e).has_value());
            const bool some_false = has_false_addresses(p->reach);
            std::optional<Guessers> who;
            if (guess) {
                who.emplace();
                for (const auto& [at, to] : sc[s].wild) {
                    if (to == addr) who->places.insert(at);
                }
            }
            Hit x{{}, e, who};
            Doubtful y{s, addr, e, {}, who};
            PMap misses;
            p->cells.each([&](Key k, int size, Content) {
                for (Key n = 0; n < Key{1} << size; n++) {
                    const uint16_t a = static_cast<uint16_t>(k + n);
                    if (!can_hold_code(a)) continue;
                    if (missed.contains(a)) misses.insert(k + n, {1, 0});
                    else if (some_false) y.cells.push_back(k + n);
                    else x.cells.push_back(a);
                }
            });
            misses_these(s, addr, misses);
            if (!y.cells.empty()) doubtful.push_back(std::move(y));
            if (auto from = own_operand(s, addr); !from.empty()) {
                by_itself.emplace_back(std::move(from), std::move(x));
            } else {
                hit(x);
            }
        }
    }
    // Such a store only counts where nothing else is known to be stored.
    std::set<uint16_t> known;
    for (const auto& [a, x] : seen) {
        if (!x.copied.empty() || !x.stored.empty()) known.insert(a);
    }
    for (const Doubtful& y : doubtful) {
        Hit x{{}, y.value, y.who};
        PMap misses;
        for (const Key k : y.cells) {
            const uint16_t a = static_cast<uint16_t>(k);
            if (known.contains(a)) misses.insert(k, {1, 0});
            else x.cells.push_back(a);
        }
        misses_these(y.scope, y.addr, misses);
        hit(x);
    }
    for (bool more = true; more;) {
        more = false;
        // A handler that is put back later was stored somewhere else until then.
        for (auto& [a, x] : seen) {
            for (const uint16_t from : x.moved) {
                const auto source = seen.find(from);
                const RamByte& y = out[from];
                RamByte& to = out[a];
                if (source != seen.end() && source->second.copied.size() + source->second.stored.size() > MAX_VERSIONS) {
                    // That is a buffer for other things as well.
                    more = more || !to.more;
                    to.more = true;
                } else if (source != seen.end()) {
                    for (const uint8_t v : source->second.copied) more = add(x.stored, v) || more;
                    for (const uint8_t v : source->second.stored) more = add(x.stored, v) || more;
                }
                more = more || (y.more && !to.more) || (y.zero && !to.zero) || (y.cleared && !to.cleared);
                to.more = to.more || y.more;
                to.zero = to.zero || y.zero;
                to.cleared = to.cleared || y.cleared;
                if (const auto who = found.guessers.find(from); who != found.guessers.end()) {
                    Guessers& mine = found.guessers[a];
                    const size_t before = mine.scopes.size() + mine.places.size();
                    mine.add(who->second);
                    more = more || mine.scopes.size() + mine.places.size() != before;
                }
            }
        }
        // Code in RAM that stores something at an address which is a part of it does not change
        // itself, unless something else can change that address.
        std::erase_if(by_itself, [&](const auto& x) {
            const bool open = std::any_of(x.first.begin(), x.first.end(), [&](uint16_t a) { return out[a].more; });
            if (open) hit(x.second);
            more = more || open;
            return open;
        });
    }
    for (auto& [a, x] : seen) {
        // A handler in RAM is often a jump that is replaced by a plain return while it is
        // not wanted.
        constexpr uint8_t JP = 0xC3, EI = 0xFB, RET = 0xC9, RETI = 0xD9;
        const auto& best = !x.copied.empty() ? x.copied : !x.filled.empty() ? x.filled : x.stored;
        const bool hook = contains(best, JP) && std::all_of(best.begin(), best.end(), [](uint8_t v) {
            return v == JP || v == EI || v == RET || v == RETI;
        });
        RamByte& y = out[a];
        if (best.size() <= 1 || hook) y.likely = hook ? JP : best.empty() ? uint8_t{0} : best[0];
        if (!x.copied.empty() || !x.stored.empty() || !y.numbers.empty()) found.known.insert(a);
        y.numbers.insert(y.numbers.end(), x.copied.begin(), x.copied.end());
        for (const uint8_t v : x.stored) add(y.numbers, v);
        y.alone = x.stored;
        if (y.zero || y.cleared) y.alone.push_back(0);
        std::sort(y.alone.begin(), y.alone.end());
        std::sort(y.numbers.begin(), y.numbers.end());
    }
    for (auto& [a, x] : out) {
        if (!seen.contains(a) && !x.more) x.likely = uint8_t{0};
    }
    return found;
}

/// Where certain code has put a number, and nothing that is unknown, that is what is there. What
/// guessed code stores over it does not make it less certain. It is only followed as a guess, if
/// it is a number, and the listing names it (`not_counted`). Everywhere else all stores count.
std::map<uint16_t, RamByte> Analyzer::collect_ram_code() {
    real = find_real();
    const StoredCode sure = stored_code(nullptr, real);
    StoredCode all = stored_code(&sure, real);
    not_counted.clear();
    for (const uint16_t a : sure.known) {
        const RamByte& mine = sure.bytes.at(a);
        const auto who = all.guessers.find(a);
        if (mine.more || who == all.guessers.end()) continue;
        RamByte& x = all.bytes[a];
        std::vector<uint8_t> guessed;
        std::set_difference(x.numbers.begin(), x.numbers.end(), mine.numbers.begin(), mine.numbers.end(), std::back_inserter(guessed));
        x = mine;
        if (x.numbers.size() + guessed.size() <= MAX_VERSIONS) x.guessed = std::move(guessed);
        const Key k = plain_cell(a);
        if (const auto* vals = sure.aimed.get(k)) all.aimed.insert(k, *vals);
        else all.aimed.erase(k);
        not_counted.emplace(a, std::move(who->second));
    }
    passed_by = std::move(all.passed_by);
    aimed = std::move(all.aimed);
    return std::move(all.bytes);
}

/// What is found out about code in RAM decides which stores there are, and those what the
/// code is. If a byte keeps changing, it counts as not certain after a while, whatever is stored
/// there. As nothing about it changes any more then, this ends.
void Analyzer::settle_ram_code(std::map<uint16_t, RamByte>& code, const Volatile& aimed_before) {
    std::set<uint16_t> all;
    for (const auto& [a, _] : code) all.insert(a);
    for (const auto& [a, _] : ram_code) all.insert(a);
    for (const uint16_t a : all) {
        const auto now = code.find(a), before = ram_code.find(a);
        if (before != ram_code.end() && before->second.restless) {
            code[a] = before->second;
            continue;
        }
        const auto* aimed_then = aimed_before.get(plain_cell(a));
        const auto* aimed_now = aimed.get(plain_cell(a));
        // The same for what is only a guess. That stops on its own, and takes nothing with it.
        if (now != code.end() && before != ram_code.end() && now->second.guessed != before->second.guessed) {
            uint8_t& changes = guessed_changes[a];
            if (changes < MAX_CODE_CHANGES) changes++;
            else now->second.guessed = before->second.guessed;
        }
        const auto but_guesses = [](RamByte x) {
            x.guessed.clear();
            return x;
        };
        const bool same = now != code.end() && before != ram_code.end() && but_guesses(now->second) == but_guesses(before->second) &&
                          (aimed_then ? *aimed_then : std::vector<E>{}) == (aimed_now ? *aimed_now : std::vector<E>{});
        // The first time is no change.
        if (same || (before == ram_code.end() && !ram_code_changes.contains(a))) {
            ram_code_changes.try_emplace(a, uint8_t{0});
            continue;
        }
        if (++ram_code_changes[a] <= MAX_CODE_CHANGES) continue;
        // More rounds would not make it certain. A few numbers can still be worth following.
        RamByte& x = code[a];
        if (before != ram_code.end()) {
            const RamByte& old = before->second;
            x.numbers.insert(x.numbers.end(), old.numbers.begin(), old.numbers.end());
            sort_unique(x.numbers);
            if (old.likely) x.likely = old.likely;
        }
        if (x.numbers.size() > MAX_VERSIONS) x.numbers.clear();
        x.alone = x.numbers;
        x.more = x.restless = true;
    }
}

void Analyzer::run_passes(const std::function<void(const Analyzer&)>& progress) {
    while (passes < opt.max_passes) {
        passes++;
        rank_routines();
        settle();
        sweep();
        if (stopped) break;
        find_certain();
        bool changed = add_interrupts();
        changed |= find_wram_bank();
        find_certain();
        changed |= inline_stack_tricks();
        changed |= follow_stacks_off_ram();
        changed |= find_routine_at_38();
        changed |= learn_calls();
        changed |= look_again_at_returns();
        changed |= find_tail_calls();
        changed |= find_shared_returns();
        changed |= rescan();
        changed |= watch_tasks();
        const Volatile aimed_before = aimed;
        auto code = collect_ram_code();
        settle_ram_code(code, aimed_before);
        const auto what = [](const std::map<uint16_t, RamByte>& all, uint16_t a) {
            const auto x = all.find(a);
            return x == all.end() ? std::nullopt : std::optional(x->second);
        };
        const auto aimed_at = [&](const Volatile& all, uint16_t a) {
            const auto known = code.find(a);
            const bool settled = known == code.end() || !known->second.restless;
            const auto* vals = settled ? all.get(plain_cell(a)) : nullptr;
            return vals ? *vals : std::vector<E>{};
        };
        const bool matters = std::any_of(code_used.begin(), code_used.end(), [&](uint16_t a) {
            return what(code, a) != what(ram_code, a) || aimed_at(aimed, a) != aimed_at(aimed_before, a);
        });
        ram_code = std::move(code);
        if (matters) {
            code_changed_at = ++walks;
            done_before.clear();
            for (const ScopeId s : live_scopes()) {
                if (addr_of(sc[s].loc) >= 0x8000) rewalk(s);
            }
        }
        changed |= reject_bad_targets();
        rested = false;
        changed |= resolve_jumps();
        changed |= find_unsure_returns();
        while (simplify()) {
            // One symbol less can make others unnecessary.
            changed = true;
            settle();
            if (stopped) break;
        }
        if (!changed && queue.empty() && rested) {
            no_rest = true;
            changed = resolve_jumps();
            no_rest = false;
        }
        if (!changed && queue.empty()) changed = follow_pointers();
        if (!changed && queue.empty() && !stopped) changed = review_targets();
        // Before that, lists are not finished, and what speaks against a target can still go away.
        if (!changed && queue.empty() && !stopped) changed = weigh_targets();
        // Nor is it known before that which ends stay open.
        if (!changed && queue.empty() && !stopped) changed = find_open_ends();
        if (!changed && queue.empty() && !rejected.empty() && chances > 0) {
            // What was held against these targets may have been wrong itself.
            chances--;
            rejected.clear();
            changed = true;
        }
        if (progress) progress(*this);
        if (!changed && queue.empty()) break;
        if (passes == opt.max_passes) stopped = std::format("the limit of {} passes was reached", passes);
    }
    settle();
    sweep();
    find_certain();
    find_never_run();
    doubt_stacks();
    doubt_callers();
    for (const auto& [x, _] : calls_off_ram()) stack_lost.push_back(sites[x].loc);
    stack_lost.insert(stack_lost.end(), doubtful_pushes.begin(), doubtful_pushes.end());
    std::sort(stack_lost.begin(), stack_lost.end());
    stack_lost.erase(std::unique(stack_lost.begin(), stack_lost.end()), stack_lost.end());
    name_versions();
}

void Analyzer::name_versions() {
    std::set<uint16_t> used;
    for (const ScopeId s : live_scopes()) {
        used.insert(version_of(sc[s].loc));
        for (const JumpId id : sc[s].jumps) {
            if (jumps[id].kind != JumpKind::Code) continue;
            for (const auto& [to, _] : jumps[id].targets) used.insert(version_of(to));
        }
    }
    used.erase(uint16_t{0});
    uint16_t name = 0;
    for (const uint16_t v : used) versions[v].name = ++name;
}

/// Results of executing code outright may be out of date.
void Analyzer::forget_runs() {
    for (Site& s : sites) {
        if (s.run) s.run->outdated = true;
    }
    ran_past.clear();
    done_before.clear();
}

void Analyzer::rewalk_readers(const FxSet<Key>& cells) {
    for (const ScopeId s : live_scopes()) {
        const auto& reads = sc[s].reads;
        if (std::any_of(reads.begin(), reads.end(), [&](Key k) { return cells.contains(k); })) rewalk(s);
    }
}

/// Whether interrupt handler `id` ends with something else in register `r` than it had at
/// the start. A wrong target in it does not say anything about that. So if one way out
/// restores the register, only code that is certain can say otherwise.
bool Analyzer::loses(FuncId id, Key r) const {
    if (!f[id].summary || f[id].guess) return false;
    FxSet<E> seen;
    // Whether there is a way to the end that restores it, or one that is certain and does
    // not. `v` is what the register holds in routine `g`.
    const auto look = [&](const auto& self, FuncId g, E v, bool restored) -> bool {
        v = ar.eval(v);
        const Node n = ar.node(v);
        if (n.op == Op::In && n.a == g && n.b == r) return restored;
        if (n.b != r || (n.op != Op::Phi && n.op != Op::Out)) return !restored;
        if (!seen.insert(v)) return false;
        if (n.op == Op::Phi) {
            if (restored && at_entry(sc[n.a])) return true;
            return std::any_of(sc[n.a].parents.begin(), sc[n.a].parents.end(), [&](ScopeId p) {
                if (!restored && !certain.contains(p)) return false;
                return std::any_of(sc[p].succ.begin(), sc[p].succ.end(), [&](const Edge& e) {
                    return e.to == n.a && !e.dead && (restored || !guessed(p, e.from, sc[n.a].loc)) &&
                           self(self, g, e.state.r[r], restored);
                });
            });
        }
        const Site& x = sites[n.a];
        const bool before = self(self, g, x.state.r[r], restored);
        if (before != restored) return before;
        return std::any_of(x.callees.begin(), x.callees.end(), [&](FuncId h) {
            return f[h].summary && (restored || !guessed(x.scope, x.loc, f[h].entry)) &&
                   self(self, h, f[h].summary->r[r], restored);
        });
    };
    const E end = f[id].summary->r[r];
    if (look(look, id, end, false)) return true;
    seen.clear();
    return !look(look, id, end, true);
}

/// Start a lane for each interrupt that could be enabled, and note which memory
/// their handlers change.
bool Analyzer::add_interrupts() {
    constexpr Key IE = mem_key(0, 0xFFFF);
    const auto live = live_scopes();
    const bool ei = std::any_of(live.begin(), live.end(), [&](ScopeId s) {
        const auto& is = sc[s].instrs;
        return std::any_of(is.begin(), is.end(), [](const Instr& i) { return !i.cb && (i.op == 0xFB || i.op == 0xD9); });
    });
    bool changed = false;
    // What certain code enables, and what any code does.
    unsigned sure = 0, mask = 0;
    hard_enables.clear();
    enabled_by_paths = 0;
    if (ei) {
        if (const auto* vals = run_writes.get(IE)) {
            for (const uint8_t v : *vals) mask |= v;
        }
        std::map<E, std::pair<ScopeId, bool>> exprs;
        for (const ScopeId s : live) {
            for (const auto& [k, e] : sc[s].writes) {
                if (k == IE) exprs.try_emplace(ar.eval(e), s, false).first->second.second |= certain.contains(s);
            }
        }
        if (!exprs.empty()) {
            const Stores all = stores();
            for (const auto& [e, from] : exprs) {
                const auto bits = possible_bits(e, all);
                if (!bits) hard_enables.emplace_back(from.first, e, from.second);
                (from.second ? sure : mask) |= bits.value_or(0);
            }
        }
        // What the others store is only known when `Values` has said it. Until then it can be anything:
        // if a handler turned up late, much that was found before would not be true any more. Those that
        // nothing enables are taken out again (`withdraw_handlers`).
        enabled_by_paths = static_cast<uint8_t>(sure | mask);
        if (!enables_followed) {
            for (const auto& [s, e, known] : hard_enables) (known ? sure : mask) |= 0x1F;
        }
        sure |= enabled_by_sets.sure;
        mask |= sure | enabled_by_sets.all;
        for (Func& x : f) {
            if (x.kind.tag != Kind::Interrupt) continue;
            x.guess = (sure >> x.kind.n & 1) == 0;
            if (!x.retired || (mask >> x.kind.n & 1) == 0) continue;
            x.retired = false;
            rewalk(x.first());
            changed = true;
        }
        for (uint8_t n = 0; n < 5; n++) {
            const Kind kind{Kind::Interrupt, n};
            const bool known = std::any_of(f.begin(), f.end(), [&](const Func& x) { return x.kind == kind; });
            if ((mask >> n & 1) == 0 || known) continue;
            State init = State::at_entry(ar, static_cast<uint32_t>(f.size()));
            init.r[reg::IME] = ar.k(0);
            const FuncId id = add_func(static_cast<Loc>(0x40 + 8 * n), kind, std::move(init));
            f[id].guess = (sure >> n & 1) == 0;
            changed = true;
        }
    }
    Volatile now;
    Handlers fresh_handlers;
    fresh_handlers.enabled = mask & 0x1F;
    maybe_lost = {};
    for (const Func& x : f) {
        if (x.kind.tag != Kind::Interrupt || x.retired || !x.summary) continue;
        const uint8_t bit = static_cast<uint8_t>(1u << x.kind.n);
        const FuncId id = static_cast<FuncId>(&x - f.data());
        for (Key r = 0; r < reg::SP; r++) {
            const E after = ar.eval(x.summary->r[r]);
            if (after == ar.sym(Op::In, id, r, 0)) continue;
            (loses(id, r) ? fresh_handlers.registers : maybe_lost)[x.kind.n] |= 1u << r;
            now[r].push_back(after);
        }
        const auto writes = [&](Key k) {
            fresh_handlers.writers[leads.banks.any(k)] |= bit;
            fresh_handlers.cells[x.kind.n].insert(leads.banks.any(k), {1, 0});
        };
        // To select another bank for a while changes nothing.
        constexpr Key SVBK = mem_key(0, 0xFF70);
        const auto bank = x.summary->mem.get(SVBK);
        const bool same_work = !bank || same_bank(tree_of(ar, SVBK, *bank), ar.sym(Op::In, id, SVBK, 0));
        // Cells that it may have stored to through a pointer.
        PMap maybe;
        x.summary->mem.each([&](Key k, int size, Content c) {
            for (Key n = 0; n < Key{1} << size; n++) {
                if (k + n == SVBK && same_work) continue;
                if (is_mem(k)) {
                    writes(k + n);
                    now[k + n].push_back(tree_of(ar, k + n, c));
                } else if (is_loose(ar, k + n)) {
                    if (const PMap* cells = leads.to.get((k + n) & ~SYM)) maybe.overlay(*cells);
                }
            }
        });
        PMap blurred = x.blurred;
        const Registers& r = x.summary->r;
        const auto same = [&](Key k) { return ar.eval(r[k]) == ar.sym(Op::In, id, k, 0); };
        if (same(reg::RAM_BANK) && same(reg::BANK_MODE)) {
            blurred = without_switches(leads.banks, 0xA000, x.summary->mem, std::move(blurred));
        }
        if (same_work) blurred = without_switches(leads.banks, 0xD000, x.summary->mem, std::move(blurred));
        maybe.overlay(blurred);
        maybe.each([&](Key k, int size, Content) {
            if (is_sym(k)) return;
            for (Key n = 0; n < Key{1} << size; n++) {
                writes(k + n);
                auto& vals = now[k + n];
                if (const auto* more = loose.get(k + n)) vals.insert(vals.end(), more->begin(), more->end());
            }
        });
    }
    // If it is not known where a handler returns to, it can still have come back to what it
    // interrupted. Then everything that it stores on any way counts.
    uint8_t open = 0;
    for (const Func& x : f) {
        if (x.kind.tag != Kind::Interrupt || x.retired || x.summary) continue;
        const bool ends = std::any_of(x.scopes.begin(), x.scopes.end(), [&](ScopeId s) {
            const End::Tag end = sc[s].end.tag;
            return sc[s].entry && !sc[s].dead && (end == End::Unbalanced || end == End::Unresolved);
        });
        if (ends) open |= static_cast<uint8_t>(1u << x.kind.n);
    }
    const auto run_by = open != 0 ? run_by_handlers() : FxMap<ScopeId, uint8_t>{};
    for (const auto& [s, all] : run_by) {
        const uint8_t who = all & open;
        if (who == 0) continue;
        const auto writes = [&](Key k) {
            fresh_handlers.writers[leads.banks.any(k)] |= who;
            for (size_t n = 0; n < fresh_handlers.cells.size(); n++) {
                if ((who >> n & 1) != 0) fresh_handlers.cells[n].insert(leads.banks.any(k), {1, 0});
            }
        };
        for (const auto& [k, e] : sc[s].writes) {
            if (!is_mem(k)) continue;
            writes(k);
            now[k].push_back(ar.eval(e));
        }
        for (const auto& [addr, _] : sc[s].wild_values) {
            const PMap* cells = leads.of(addr);
            if (!cells) continue;
            cells->each([&](Key k, int size, Content) {
                for (Key n = 0; n < Key{1} << size; n++) {
                    writes(k + n);
                    if (const auto* more = loose.get(k + n)) now[k + n].insert(now[k + n].end(), more->begin(), more->end());
                }
            });
        }
    }
    for (auto& [k, vals] : now) vol.insert(k, std::move(vals));
    return use_handlers(std::move(fresh_handlers)) || changed;
}

/// Take out the handlers of interrupts that nothing enables. In the first passes there is wrong code,
/// or code whose callers are not found yet, and what that stores can be anything. Returns whether
/// there was one. If one comes back again and again, it stays.
bool Analyzer::withdraw_handlers(uint8_t enabled) {
    constexpr uint8_t MAX_WITHDRAWN = 2;
    bool changed = false;
    for (FuncId id = 0; id < f.size(); id++) {
        Func& x = f[id];
        if (x.kind.tag != Kind::Interrupt || x.retired || (enabled >> x.kind.n & 1) != 0) continue;
        // The program can also call it.
        if (x.withdrawn >= MAX_WITHDRAWN || !x.callers.empty()) continue;
        x.withdrawn++;
        reset(id);
        x.retired = true;
        x.summary.reset();
        changed = true;
    }
    return changed;
}

/// Work out what is stored in `IE` where that is hard: by code that has saved it and puts it back,
/// and through pointers that can lead there. That is made of numbers and of what was there before, or
/// in the cells where it was saved. So a bit can only be set if one of the numbers has it: start
/// with none and go on until there is no new one. Everything else is left to `Values`. If it can be
/// what a cell held before anything was stored there, it can be anything. Not all stores through
/// pointers count: see `Ranges::can_enable`. Returns whether anything is different from before.
bool Analyzer::find_enabled(Values& v) {
    constexpr Key IE = mem_key(0, 0xFFFF);
    constexpr uint8_t ALL = 0xFF;
    struct Store {
        ScopeId scope;
        E addr, val;
        const PMap* cells;
    };
    const auto live = live_scopes();
    std::vector<Store> wild;
    for (const ScopeId s : live) {
        for (const auto& [addr, val] : sc[s].wild_values) {
            const Pointer* p = pointers.get({s, addr});
            if (p && p->reach.can_enable() && !p->cells.empty()) wild.push_back({s, addr, ar.eval(val), &p->cells});
        }
    }
    struct Cell {
        std::vector<std::pair<ScopeId, E>> stored;
        uint8_t bits = 0;
    };
    std::map<Key, Cell> cells;
    std::vector<Key> fresh;
    const auto look_at = [&](Key k) -> uint8_t {
        const auto [at, is_new] = cells.try_emplace(k);
        if (is_new) fresh.push_back(k);
        return at->second.bits;
    };
    // The bits that a tree can have, as far as is known by now.
    const auto bits_of = [&](const auto& self, ScopeId s, E e) -> uint8_t {
        const Node n = ar.node(e);
        switch (n.op) {
            case Op::Const: return static_cast<uint8_t>(n.a);
            case Op::And: return self(self, s, n.a) & self(self, s, n.b);
            case Op::Or: case Op::Xor: return self(self, s, n.a) | self(self, s, n.b);
            case Op::In: case Op::Phi: case Op::Out: case Op::Vol:
                if (is_mem(n.b) && reads_back(*rom, static_cast<uint16_t>(n.b), opt.cgb)) return look_at(leads.banks.any(n.b));
                break;
            default: break;
        }
        const Ranges its = v.reach(s, e);
        if (its.empty() || !its.certain()) return ALL;
        uint8_t bits = 0;
        for (const uint16_t x : its.list()) bits |= static_cast<uint8_t>(x);
        return bits;
    };
    // What was in a cell before the first store is not among its bits. If it can be that, it is anything.
    Enabled old;
    for (const auto& [s, e, known] : hard_enables) {
        if (!v.may_be_old(s, e)) continue;
        old.all = 0x1F;
        if (known) old.sure = 0x1F;
    }
    for (const Store& w : wild) {
        if (w.cells->contains(IE) && v.may_be_old(w.scope, w.val)) old.all = 0x1F;
    }
    Enabled now;
    for (bool changed = true; changed;) {
        changed = false;
        look_at(IE);
        while (!fresh.empty()) {
            const Key k = fresh.back();
            fresh.pop_back();
            Cell& c = cells[k];
            for (const Key x : leads.banks.alike(k)) {
                if (const auto* vals = run_writes.get(x)) {
                    for (const uint8_t n : *vals) c.bits |= n;
                }
                for (const ScopeId s : live) {
                    for (const auto& [to, e] : sc[s].writes) {
                        if (to == x) c.stored.emplace_back(s, ar.eval(e));
                    }
                }
                for (const Store& w : wild) {
                    if (w.cells->contains(x)) c.stored.emplace_back(w.scope, w.val);
                }
            }
            changed = true;
        }
        for (auto& [k, c] : cells) {
            uint8_t bits = 0;
            for (const auto& [s, e] : c.stored) bits |= bits_of(bits_of, s, e);
            changed = changed || (bits & ~c.bits) != 0;
            c.bits |= bits;
        }
        now = old;
        for (const auto& [s, e, known] : hard_enables) {
            const uint8_t bits = bits_of(bits_of, s, e) & 0x1F;
            now.all |= bits;
            if (known) now.sure |= bits;
        }
        for (const Store& w : wild) {
            // It may just as well have been another cell, so that does not make a handler certain.
            if (w.cells->contains(IE)) now.all |= bits_of(bits_of, w.scope, w.val) & 0x1F;
        }
        changed = changed || !fresh.empty();
    }
    // Later passes know more, so this can shrink, but not forever.
    if (enabled_changed >= 4) {
        now.all |= enabled_by_sets.all;
        now.sure |= enabled_by_sets.sure;
    }
    const bool withdrawn = withdraw_handlers(enabled_by_paths | now.all);
    // From now on, fewer interrupts can come than was assumed.
    const bool first = !enables_followed && !hard_enables.empty();
    enables_followed = true;
    if (now == enabled_by_sets) return withdrawn || first;
    enabled_changed++;
    enabled_by_sets = now;
    return true;
}

/// Whether a scope has an instruction whose effect depends on which interrupts there are.
bool Analyzer::meets_interrupts(const Scope& s) const {
    return std::any_of(s.instrs.begin(), s.instrs.end(),
                       [](const Instr& i) { return !i.cb && (i.op == 0xF3 || i.op == 0x76); }) ||
           std::any_of(s.writes.begin(), s.writes.end(), [](const auto& w) { return w.first == mem_key(0, 0xFFFF); });
}

/// Walk again what depends on something new about the interrupt handlers.
bool Analyzer::use_handlers(Handlers now) {
    // Later passes know more, so this can shrink, but not forever.
    if (handlers_changed >= 8) {
        for (const auto& [k, who] : handlers.writers) now.writers[k] |= who;
        for (size_t n = 0; n < now.cells.size(); n++) {
            now.cells[n].overlay(handlers.cells[n]);
            now.registers[n] |= handlers.registers[n];
        }
        now.enabled |= handlers.enabled;
    }
    for (const auto& [addr, cells] : leads.to) {
        uint8_t who = 0;
        for (size_t n = 0; n < now.cells.size(); n++) {
            if (!now.cells[n].empty() && share_cells(cells, now.cells[n])) who |= static_cast<uint8_t>(1u << n);
        }
        if (who != 0) now.behind.insert(addr, who);
    }
    // An address can go out of use because of what is noted here. It must not come and go.
    for (const auto& [addr, who] : handlers.behind) {
        if (!leads.to.contains(addr) || behind_shrunk >= 4) now.behind[addr] |= who;
    }
    const auto differ = [](const auto& a, const auto& b) {
        if (a.size() != b.size()) return true;
        for (const auto& [k, who] : a) {
            const uint8_t* other = b.get(k);
            if (!other || *other != who) return true;
        }
        return false;
    };
    const bool cells = differ(now.writers, handlers.writers), behind = differ(now.behind, handlers.behind);
    const bool registers = now.registers != handlers.registers, enabled = now.enabled != handlers.enabled;
    if (!cells && !behind && !registers && !enabled) return false;
    handlers_changed += cells || registers || enabled;
    behind_shrunk += std::any_of(handlers.behind.begin(), handlers.behind.end(), [&](const auto& x) {
        const uint8_t* who = now.behind.get(x.first);
        return ((who ? *who : 0) & x.second) != x.second;
    });
    const Handlers old = std::exchange(handlers, std::move(now));
    const auto other = [&](Key k) { return handlers.write(leads.banks, k) != old.write(leads.banks, k); };
    for (const ScopeId s : live_scopes()) {
        const Scope& x = sc[s];
        const bool waits =
            x.instrs.size() <= 8 && std::any_of(x.succ.begin(), x.succ.end(), [&](const Edge& e) { return e.to == s; });
        // Where interrupts are on, every instruction notes which of them can arrive.
        const bool affected = enabled || std::any_of(x.reads.begin(), x.reads.end(), other) || meets_interrupts(x) ||
                              (registers && waits) ||
                              std::any_of(x.wild_reads.begin(), x.wild_reads.end(), [&](const auto& r) {
                                  const uint8_t *a = handlers.behind.get(r.second), *b = old.behind.get(r.second);
                                  return (a ? *a : 0) != (b ? *b : 0);
                              });
        if (affected) rewalk(s);
    }
    forget_runs();
    return true;
}

/// Whether `e` can be in a cell, if that is code in RAM of which only numbers are known. Anything
/// else is from code that is only a guess, and left out (`not_counted`).
bool Analyzer::counts_in(Key k, E e) const {
    return !only_numbers(k) || handed_numbers(e) || content_of(ar.node(ar.eval(e)));
}

/// What stores through pointers leave in a cell. If all that is ever stored in a byte of code is
/// known as numbers, these are the ones that such stores can put there.
std::vector<E> Analyzer::by_pointer_in(Key k) const {
    const auto* vals = stored_by_pointer(k).get(k);
    if (!vals || !only_numbers(k)) return vals ? *vals : std::vector<E>{};
    std::vector<E> out;
    for (const E e : *vals) {
        const auto handed = handed_numbers(e);
        const RamByte& known = *stored_in(static_cast<uint16_t>(k));
        for (const uint8_t v : handed ? *handed : known.numbers) {
            if (!contains(known.guessed, v)) out.push_back(ar.k(v));
        }
    }
    return out;
}

std::vector<E> Analyzer::also_stored(Key k, uint32_t when) const {
    std::vector<E> out;
    const auto add = [&](const Volatile& from, Key x) {
        if (const auto* more = from.get(x)) out.insert(out.end(), more->begin(), more->end());
    };
    for (const JumpId id : k < NREG ? switches_at(ar.at_of(when)) : std::vector<JumpId>{}) {
        out.push_back(jumps[id].registers[k]);
    }
    const std::vector<Key> all = is_mem(k) ? leads.banks.alike(k) : std::vector<Key>{k};
    // Interrupts are not always a reason.
    for (const Key x : all) {
        if (!ar.only_pointers(when)) add(vol, x);
        const auto more = by_pointer_in(x);
        out.insert(out.end(), more.begin(), more.end());
        // Other code can have run since, and not only through a pointer.
        add(in_tasks, x);
    }
    // Something else was stored in the bank that was selected then.
    if (is_mem(k) && leads.banks.switched(k)) {
        for (const Key x : all) {
            if (x != k) add(in_banks, x);
        }
    }
    return out;
}

/// Most Color games leave the WRAM bank register alone, or always write the same
/// bank; then banked WRAM needs no bank tracking.
bool Analyzer::find_wram_bank() {
    if (!opt.cgb || !wram_bank) return false;
    const Stores all = stores();
    const auto* vals = all.get(mem_key(0, 0xFF70));
    const bool one = !vals || std::all_of(vals->begin(), vals->end(), [&](E e) {
        const auto v = ar.number(e);
        return v && (*v & 7) <= 1;
    });
    if (one) return false;
    wram_bank.reset();
    leads.banks.work = 8;
    // Other names for the same cells.
    call_stack = {};
    others_write = {};
    loose.clear();
    leads.to.clear();
    leads.wide.clear();
    leads.fleeting.clear();
    leads.halved.clear();
    leads.all = {};
    handlers = {};
    pointers.clear();
    for (const ScopeId s : live_scopes()) rewalk(s);
    forget_runs();
    return true;
}

/// Whether control only comes back from the call at `at`, one of `calls`, if instructions in RAM
/// are what they are taken to be.
bool Analyzer::returns_unsurely(const std::vector<SiteId>& calls, Loc at) const {
    if (unsure_returns.empty()) return false;
    const auto site = std::find_if(calls.begin(), calls.end(), [&](SiteId x) { return sites[x].loc == at; });
    if (site == calls.end()) return false;
    const Site& x = sites[*site];
    // It was executed, with code that is certain.
    if (x.run && x.run->result) return false;
    return !x.callees.empty() && std::all_of(x.callees.begin(), x.callees.end(), [&](FuncId g) { return unsure_returns.contains(g); });
}

/// Find the routines that only return that way. Returns whether that changes anything.
bool Analyzer::find_unsure_returns() {
    FxSet<FuncId> now;
    for (FuncId id = 0; id < f.size(); id++) {
        const Func& x = f[id];
        if (x.retired || x.kind.tag != Kind::Routine) continue;
        bool sure = false, doubtful = false;
        FxSet<ScopeId> seen;
        std::vector<ScopeId> todo{x.first()};
        while (!todo.empty() && !sure) {
            const ScopeId s = todo.back();
            todo.pop_back();
            if (sc[s].loc == EXIT) sure = true;
            if (sc[s].unsure) doubtful = true;
            if (sure || !sc[s].entry || sc[s].unsure || !seen.insert(s)) continue;
            for (const Edge& e : sc[s].succ) {
                if (e.kind == EdgeKind::AfterCall && returns_unsurely(sc[s].sites, e.from)) doubtful = true;
                else if (!e.dead) todo.push_back(e.to);
            }
        }
        // What keeps changing stays a guess, so that this ends.
        const uint8_t* changes = unsure_changes.get(id);
        if ((!sure && doubtful) || (changes && *changes >= 6)) now.insert(id);
    }
    bool changed = false;
    for (FuncId id = 0; id < f.size(); id++) {
        if (now.contains(id) == unsure_returns.contains(id)) continue;
        unsure_changes[id]++;
        for (const SiteId x : f[id].callers) rewalk(sites[x].scope);
        changed = changed || !f[id].callers.empty();
    }
    unsure_returns = std::move(now);
    return changed;
}

/// Where control leaves scope `s` for a place that is not known. `open` has the routines with such
/// an end: if one of them does not come back, a way back may only be missing.
std::optional<Loc> Analyzer::open_end(ScopeId s, const std::map<FuncId, Loc>& open) const {
    const Scope& x = sc[s];
    const Loc last = x.instrs.empty() ? x.loc : x.instrs.back().loc;
    for (const JumpId j : x.jumps) {
        if (!jumps[j].is_whole() && !ar.as_const(jumps[j].dest)) return jumps[j].loc;
    }
    switch (x.end.tag) {
        case End::Unresolved: case End::GaveUp: case End::NoCode: case End::Unbalanced: return last;
        case End::NeverReturns:
            for (const SiteId site : x.sites) {
                for (const FuncId g : sites[site].callees) {
                    if (!f[g].summary && (open.contains(g) || unsure_returns.contains(g))) return last;
                }
            }
            return std::nullopt;
        default: break;
    }
    if (x.end.partly || (x.returns && !all_returns_known(*x.returns, x.func))) return last;
    return std::nullopt;
}

/// Find the routines that may return in a way that was not found. What their callers know after the
/// call is not certain then (`doubt_results`). This is only looked at when nothing else changes any
/// more: until then, most jumps lead nowhere.
bool Analyzer::find_open_ends() {
    std::map<FuncId, Loc> now;
    const auto live = live_scopes();
    for (size_t before = SIZE_MAX; before != now.size();) {
        before = now.size();
        for (const ScopeId s : live) {
            if (sc[s].dead || f[sc[s].func].kind.tag != Kind::Routine) continue;
            const auto at = open_end(s, now);
            if (!at) continue;
            const auto known = now.emplace(sc[s].func, *at).first;
            known->second = std::min(known->second, *at);
        }
    }
    bool changed = false;
    for (FuncId id = 0; id < f.size(); id++) {
        const auto was = open_ends.find(id);
        if (now.contains(id) == (was != open_ends.end())) continue;
        // What is open for the second time stays so. Else this might never end.
        if (was != open_ends.end() && open_changes[id] >= 3) {
            now.insert(*was);
            continue;
        }
        open_changes[id]++;
        for (const SiteId x : f[id].callers) rewalk(sites[x].scope);
        changed = changed || !f[id].callers.empty();
    }
    open_ends = std::move(now);
    open_calls = {};
    open_cells = {};
    for (const auto& [id, _] : open_ends) {
        for (const SiteId x : f[id].callers) open_calls.insert(sites[x].loc);
        if (!f[id].summary) continue;
        f[id].summary->mem.each([&](Key k, int size, Content) {
            if (!is_sym(k)) open_cells.put(k, size, {1, 0});
        });
    }
    return changed;
}

/// Whether `n` is what a call leaves that can also return in a way that was not found.
bool Analyzer::left_by_open_call(const Node& n) const {
    return n.op == Op::Vol && (n.b < NREG ? open_calls.contains(ar.at_of(n.c)) : is_mem(n.b) && open_cells.contains(n.b));
}

/// If one of `callees` can also return in a way that was not found, anything can be in the
/// registers and in the cells that it changes. What was found is still the best guess.
void Analyzer::doubt_results(const Walk& w, SiteId site, const std::vector<FuncId>& callees, State& after) {
    if (std::none_of(callees.begin(), callees.end(), [&](FuncId g) { return open_ends.contains(g); })) return;
    const State& before = sites[site].state;
    for (Key r = 0; r < NREG; r++) {
        const E held = ar.eval(after.r[r]);
        // Without these nothing could go on: pushes and pops are assumed to balance, and most
        // routines restore the bank.
        if (r == reg::SP || (r >= reg::IME && held == ar.eval(before.r[r]))) continue;
        after.r[r] = ar.eval(ar.sym(Op::Vol, held, r, ar.in_copy(w.at, w.ctx)));
    }
    PMap cells;
    for (const FuncId g : callees) {
        if (!f[g].summary) continue;
        f[g].summary->mem.each([&](Key k, int size, Content) {
            if (!is_sym(k)) cells.put(k, size, {1, 0});
        });
    }
    after.blur(leads, cells);
}

/// Follow the program from its entry points without taking guesses.
void Analyzer::find_certain() {
    FxSet<ScopeId> seen, ways;
    std::vector<ScopeId> todo;
    for (const Func& x : f) {
        if (x.kind.tag != Kind::Routine && !x.retired && !x.guess) todo.push_back(x.first());
    }
    while (!todo.empty()) {
        const ScopeId s = todo.back();
        todo.pop_back();
        const Scope& x = sc[s];
        if (!x.entry || x.loc == EXIT) continue;
        ways.insert(s);
        if (x.unsure || !seen.insert(s)) continue;
        for (const Edge& e : x.succ) {
            const bool back = e.kind == EdgeKind::AfterCall && returns_unsurely(x.sites, e.from);
            if (!e.dead && !back && !guessed(s, e.from, sc[e.to].loc)) todo.push_back(e.to);
        }
        for (const SiteId site : x.sites) {
            for (const FuncId g : sites[site].callees) {
                if (!guessed(s, sites[site].loc, f[g].entry)) todo.push_back(f[g].first());
            }
        }
    }
    certain = std::move(seen);
    certain_ways = std::move(ways);
}

/// Conditions that contradict each other only say something about the code behind them if
/// all ways there are real. So leave out what any guess leads to, except through code that
/// is certain anyway.
void Analyzer::find_never_run() {
    FxSet<ScopeId> behind_guess;
    std::vector<ScopeId> todo;
    const auto follow = [&](ScopeId s, bool only_guesses) {
        for (const Edge& e : sc[s].succ) {
            const bool back = e.kind == EdgeKind::AfterCall && returns_unsurely(sc[s].sites, e.from);
            if (!only_guesses || back || guessed(s, e.from, sc[e.to].loc)) todo.push_back(e.to);
        }
        for (const SiteId site : sc[s].sites) {
            for (const FuncId g : sites[site].callees) {
                if (!only_guesses || guessed(s, sites[site].loc, f[g].entry)) todo.push_back(f[g].first());
            }
        }
    };
    for (const Func& x : f) {
        if (x.guess) todo.push_back(x.first());
    }
    const auto live = live_scopes();
    for (const ScopeId s : live) {
        // An instruction in RAM that is not certain is a guess as well.
        if (sc[s].unsure) todo.push_back(s);
        follow(s, true);
    }
    while (!todo.empty()) {
        const ScopeId s = todo.back();
        todo.pop_back();
        if (!certain.contains(s) && behind_guess.insert(s)) follow(s, false);
    }
    never_run = {};
    for (const ScopeId s : live) {
        if (sc[s].dead && !behind_guess.contains(s)) never_run.insert(s);
    }
}

/// What stands behind a call of a routine that uses its return address, if all its ways out say the
/// same. Before it is walked inside its callers, that address is a symbol, so this shows how far it
/// is moved and whether that depends on what is read there.
Behind Analyzer::find_behind(FuncId id) const {
    // On some way it returns like any other routine.
    if (f[id].summary) return {};
    const auto is_own = [&](E e) {
        const Node n = ar.node(e);
        return n.op == Op::In && n.a == id && n.b == KEY_RET;
    };
    const auto way = [&](const Jump& j) -> Behind {
        const E to = ar.eval(j.dest);
        const auto [base, distance] = ar.base_offset(to);
        if (base && is_own(*base)) return {Behind::Code, distance};
        const Node word = ar.node(to);
        if (word.op != Op::Concat || ar.node(word.a).op != Op::Load || ar.node(word.b).op != Op::Load) return {Behind::Unknown};
        const E slot = ar.eval(ar.node(word.b).a);
        if (!ar.follows(slot, ar.eval(ar.node(word.a).a))) return {Behind::Unknown};
        const auto [start, first] = ar.base_offset(slot);
        if (start && is_own(*start)) return {Behind::Addresses, first};
        // An index is added to it. What is only read through an address there is somewhere else.
        const auto from = ar.outer_symbols(slot);
        return std::any_of(from.begin(), from.end(), is_own) ? Behind{Behind::Addresses, 0, true} : Behind{Behind::Unknown};
    };
    std::optional<Behind> all;
    for (const ScopeId s : f[id].scopes) {
        const Scope& x = sc[s];
        if (x.dead) continue;
        const bool ends = x.end.tag == End::Edges || (x.end.tag == End::Unresolved && !x.jumps.empty());
        if (!ends || x.end.partly) return {Behind::Unknown};
        for (const JumpId j : x.jumps) {
            const Behind mine = way(jumps[j]);
            if (mine.what == Behind::Unknown || (all && all->what != mine.what)) return {Behind::Unknown};
            // If it can go to several places there, each has to be right, so one will do.
            if (!all || mine.distance < all->distance) all = mine;
        }
    }
    return all.value_or(Behind{Behind::Unknown});
}

/// Routines that use their own return address only make sense together with their
/// callers. Do not believe that of code that is only a guess.
bool Analyzer::inline_stack_tricks() {
    bool changed = false;
    for (const ScopeId s : live_scopes()) {
        const FuncId id = sc[s].func;
        if (!sc[s].touched || !certain.contains(s)) continue;
        if (f[id].kind.tag != Kind::Routine || f[id].inlined) continue;
        f[id].uses_return = true;
        f[id].behind = find_behind(id);
        looks_like_code.clear();
        set_inline(id, *sc[s].touched);
        changed = true;
    }
    return changed;
}

/// The calls whose summary does not hold because the caller's stack pointer is known, and what
/// the routine stores on the stack would go to something else than RAM.
std::vector<std::pair<SiteId, FuncId>> Analyzer::calls_off_ram() const {
    std::vector<std::pair<SiteId, FuncId>> out;
    const auto live = live_scopes();
    const bool any = std::any_of(live.begin(), live.end(), [&](ScopeId s) {
        return std::any_of(sc[s].sites.begin(), sc[s].sites.end(), [&](SiteId x) { return ar.as_const(sites[x].state.r[reg::SP]).has_value(); });
    });
    if (!any) return out;
    // What a routine calls uses the same stack. Callees come first. If a routine calls itself, one
    // turn has to do.
    std::vector<FuncId> order(f.size());
    for (FuncId id = 0; id < f.size(); id++) order[id] = id;
    std::stable_sort(order.begin(), order.end(), [&](FuncId a, FuncId b) { return f[a].rank < f[b].rank; });
    std::vector<StackUse> use(f.size());
    for (const FuncId id : order) {
        if (!origin(id).routine) continue;
        const E own = ar.sym(Op::In, id, reg::SP, 0);
        for (const ScopeId s : f[id].scopes) {
            if (!sc[s].entry) continue;
            if (!sc[s].stack.empty()) use[id].add(sc[s].stack.low, sc[s].stack.high);
            for (const SiteId x : sc[s].sites) {
                const auto [base, off] = ar.base_offset(sites[x].state.r[reg::SP]);
                if (base != own) continue;
                const int at = static_cast<int16_t>(off);
                for (const FuncId g : sites[x].callees) {
                    if (!use[g].empty()) use[id].add(at + use[g].low, at + use[g].high);
                }
            }
        }
    }
    for (const ScopeId s : live) {
        for (const SiteId x : sc[s].sites) {
            const auto sp = ar.as_const(sites[x].state.r[reg::SP]);
            if (!sp || !sites[x].by_summary) continue;
            for (const FuncId g : sites[x].callees) {
                bool lost = false;
                for (int at = use[g].low; at <= use[g].high && !lost; at++) lost = !can_hold_stack(*rom, static_cast<uint16_t>(*sp + at), opt.cgb);
                if (lost) out.emplace_back(x, g);
            }
        }
    }
    return out;
}

/// Walk such routines inside their callers, where it is known what becomes of each store. Like
/// above, do not do that for code that is only a guess.
bool Analyzer::follow_stacks_off_ram() {
    bool changed = false;
    for (const auto& [x, g] : calls_off_ram()) {
        const Site& site = sites[x];
        if (!certain.contains(site.scope) || !stack_matters.insert({Spot{site.func, {sc[site.scope].ctx, site.loc}}, g})) continue;
        rewalk(site.scope);
        changed = true;
    }
    return changed;
}

/// Whether what is at $38 is no routine: without any jump it runs into the handler of an interrupt.
/// Mostly there are only zeros.
bool Analyzer::runs_into_handler() const {
    constexpr uint16_t VECTOR = 0x40;
    const Kind handler{Kind::Interrupt, 0};
    if (std::none_of(f.begin(), f.end(), [&](const Func& x) { return x.kind == handler && !x.retired; })) return false;
    uint16_t at = 0x38;
    while (at < VECTOR) {
        const auto i = decode(loc(0, at), [&](uint16_t k) { return byte_near(loc(0, at), k); });
        if (!i || i->flow().kind != Flow::Next) return false;
        at = i->next_addr();
    }
    return true;
}

/// The byte that fills unused space is also the instruction `rst $38`. It only counts as code
/// if the program is known to have a routine there. Returns whether that is new.
bool Analyzer::find_routine_at_38() {
    constexpr uint8_t RST_38 = 0xFF;
    if (nothing_at_38 || rom->byte(0x38) == RST_38) return false;
    if (runs_into_handler()) {
        nothing_at_38 = true;
        for (const ScopeId s : live_scopes()) {
            const auto& code = sc[s].instrs;
            if (std::any_of(code.begin(), code.end(), [&](const Instr& i) { return in_filler(i.loc); })) rewalk(s);
        }
        return true;
    }
    if (calls_38) return false;
    for (const ScopeId s : live_scopes()) {
        if (!certain.contains(s) || sc[s].dead) continue;
        const auto& code = sc[s].instrs;
        calls_38 = std::any_of(code.begin(), code.end(), [&](const Instr& i) {
            return i.op == RST_38 && !i.cb && i.addr() < 0x8000 && byte_near(i.loc, 1) != RST_38;
        });
        if (!calls_38) continue;
        looks_like_code.clear();
        for (const JumpId j : live_jumps()) {
            if (jumps[j].targets.empty()) rewalk(jumps[j].scope);
        }
        return true;
    }
    return false;
}

/// How far each scope is from what is certain: the fewest guesses on the way there
/// count first (from `GUESS` on), then the fewest targets that are only likely. In code that is a
/// guess itself, a way that cannot be taken counts as one more: data that is taken for code has
/// such ways, and what is behind them must not outweigh code that can be reached.
///
/// A target that is no guess only because some code stores it is one until such code is reached
/// without a guess. Else it could be the only way to that code.
FxMap<ScopeId, uint32_t> Analyzer::doubts() const {
    FxMap<ScopeId, uint32_t> out;
    std::map<uint32_t, std::vector<ScopeId>> todo;
    FxMap<ScopeId, std::vector<std::pair<uint32_t, ScopeId>>> waiting;
    const auto is_stored = [&](const std::vector<ScopeId>& by) {
        return std::any_of(by.begin(), by.end(), [&](ScopeId s) {
            const uint32_t* n = out.get(s);
            return n && *n < GUESS;
        });
    };
    // Interrupts that depend on a guess are worth less than any other code.
    for (const Func& x : f) {
        if (x.kind.tag != Kind::Routine && !x.retired) todo[x.guess ? GUESS << 12 : 0].push_back(x.first());
    }
    while (!todo.empty()) {
        const auto first = todo.begin();
        if (first->second.empty()) {
            todo.erase(first);
            continue;
        }
        const uint32_t n = first->first;
        const ScopeId s = first->second.back();
        first->second.pop_back();
        const Scope& x = sc[s];
        if (!x.entry || x.loc == EXIT || out.contains(s)) continue;
        out.insert(s, n);
        const auto follow = [&](Loc from, ScopeId to, Loc at, bool back = false, bool never = false) {
            const Proof p = proof_of(s, from, at);
            // Code that something may have changed is one guess, not one for each instruction.
            const bool guess = p == Proof::Guess || ((sc[to].unsure || back) && !x.unsure) || (never && n >= GUESS);
            uint32_t next = n + (guess ? GUESS : p == Proof::Likely && n % GUESS + 1 < GUESS ? 1 : 0);
            if (out.contains(to)) return;
            const Jump* j = p == Proof::Likely && next < GUESS ? jump_at(s, from) : nullptr;
            if (j && j->stored_by.contains(at) && !is_stored(j->stored_by.at(at))) {
                for (const ScopeId w : j->stored_by.at(at)) waiting[w].emplace_back(next, to);
                next += GUESS;
            }
            todo[next].push_back(to);
        };
        if (const auto* targets = waiting.get(s); targets && n < GUESS) {
            for (const auto& [least, to] : *targets) todo[std::max(least, n)].push_back(to);
        }
        for (const Edge& e : x.succ) {
            follow(e.from, e.to, sc[e.to].loc, e.kind == EdgeKind::AfterCall && returns_unsurely(x.sites, e.from), e.dead);
        }
        for (const SiteId site : x.sites) {
            for (const FuncId g : sites[site].callees) follow(sites[site].loc, f[g].first(), f[g].entry);
        }
    }
    return out;
}

/// Guessed code with an instruction that starts in the middle of another one, or
/// the other way round. Compilers and people hardly ever write such code, but data
/// taken for code looks like that. Whatever depends on more guesses is wrong, or
/// else what was found later.
std::vector<ScopeId> Analyzer::out_of_step(const std::vector<ScopeId>& live) const {
    using Rank = std::pair<uint32_t, ScopeId>;
    FxMap<Loc, std::pair<Rank, uint8_t>> starts;
    const auto rank_of = [&](ScopeId s) {
        const uint32_t* d = doubt.get(s);
        return Rank{d ? *d : UINT32_MAX, s};
    };
    for (const ScopeId s : live) {
        const Rank mine = rank_of(s);
        for (const Instr& i : sc[s].instrs) {
            if (i.addr() >= 0x8000) continue;
            auto* known = starts.get(i.loc);
            if (!known) {
                starts.insert(i.loc, {mine, i.len});
            } else if (mine < known->first) {
                known->first = mine;
            }
        }
    }
    FxSet<Loc> wrong;
    for (const auto& [at, x] : starts) {
        for (uint8_t n = 1; n < x.second; n++) {
            const auto* inside = starts.get(at + n);
            if (!inside) continue;
            // If both depend on as many guesses, there is no telling, unless one
            // of them is proven.
            const uint32_t a = x.first.first, b = inside->first.first;
            if (a == b || (a / GUESS == b / GUESS && a != 0 && b != 0)) continue;
            wrong.insert(b < a ? at : at + n);
        }
    }
    std::vector<ScopeId> out;
    for (const ScopeId s : live) {
        if (rank_of(s).first == 0) continue;
        const auto& code = sc[s].instrs;
        if (std::any_of(code.begin(), code.end(), [&](const Instr& i) { return wrong.contains(i.loc); })) out.push_back(s);
    }
    return out;
}

/// Scopes that are reached without any computed jump. Whatever seems wrong there, no target of such
/// a jump is to blame for it.
FxSet<ScopeId> Analyzer::reached_directly() const {
    FxSet<ScopeId> out;
    std::vector<ScopeId> todo;
    for (const Func& x : f) {
        if (x.kind.tag != Kind::Routine && !x.retired && !x.guess) todo.push_back(x.first());
    }
    while (!todo.empty()) {
        const ScopeId s = todo.back();
        todo.pop_back();
        const Scope& x = sc[s];
        if (!x.entry || x.loc == EXIT || x.dead || !out.insert(s)) continue;
        for (const Edge& e : x.succ) {
            const bool unsure = e.kind == EdgeKind::AfterCall && returns_unsurely(x.sites, e.from);
            if (!e.dead && !unsure && e.kind != EdgeKind::Indirect && !jump_at(s, e.from)) todo.push_back(e.to);
        }
        for (const SiteId site : x.sites) {
            if (jump_at(s, sites[site].loc)) continue;
            for (const FuncId g : sites[site].callees) todo.push_back(f[g].first());
        }
    }
    return out;
}

/// Withdraw computed targets whose code runs into an illegal opcode. A jump with
/// a single target is kept: there the analysis has no alternative.
bool Analyzer::reject_bad_targets() {
    const auto live = live_scopes();
    doubt = doubts();
    start_doubt.clear();
    start_end.clear();
    for (const ScopeId s : live) {
        const uint32_t* mine = doubt.get(s);
        if (!mine || sc[s].dead || addr_of(sc[s].loc) >= 0x8000) continue;
        uint32_t& best = start_doubt.get_or(sc[s].loc, [&] { return *mine; });
        best = std::min(best, *mine);
        const auto& code = sc[s].instrs;
        Loc& end = start_end.get_or(sc[s].loc, [&] { return sc[s].loc; });
        if (!code.empty()) end = std::max(end, code.back().loc + code.back().len);
    }
    FxSet<ScopeId> bad;
    std::vector<ScopeId> todo;
    for (const ScopeId s : live) {
        if (sc[s].end.tag != End::Illegal || sc[s].dead) continue;
        bad.insert(s);
        todo.push_back(s);
    }
    // Code that leads there without a computed jump in between is bad too. What such a jump
    // reaches can also be walked inside this routine, as if it had been called.
    const auto spread = [&](const auto& may_be_bad) {
        while (!todo.empty()) {
            const ScopeId s = todo.back();
            todo.pop_back();
            for (const ScopeId p : sc[s].parents) {
                const auto& succ = sc[p].succ;
                const bool leads = std::any_of(succ.begin(), succ.end(), [&](const Edge& e) {
                    return e.to == s && !e.dead && e.kind != EdgeKind::Indirect && !jump_at(p, e.from);
                });
                if (leads && may_be_bad(p) && bad.insert(p)) todo.push_back(p);
            }
            if (!at_entry(sc[s])) continue;
            for (const SiteId x : f[sc[s].func].callers) {
                const ScopeId p = sites[x].scope;
                if (!jump_at(p, sites[x].loc) && may_be_bad(p) && bad.insert(p)) todo.push_back(p);
            }
        }
    };
    // A routine that the program runs anyway says nothing against a target that leads to it, too.
    spread([&, direct = bad.empty() ? FxSet<ScopeId>{} : reached_directly()](ScopeId s) { return !direct.contains(s); });
    for (const ScopeId s : out_of_step(live)) {
        if (bad.insert(s)) todo.push_back(s);
    }
    spread([&](ScopeId s) {
        const uint32_t* d = doubt.get(s);
        return !d || *d > 0;
    });
    if (bad.empty()) return false;
    bool changed = false;
    for (const ScopeId s : live) {
        const auto doomed = [&](Loc t) {
            for (const Edge& e : sc[s].succ) {
                if (sc[e.to].loc == t && bad.contains(e.to)) return true;
            }
            const FuncId* g = by_entry.get(t);
            return g && *g != sc[s].func && !f[*g].retired && bad.contains(f[*g].first());
        };
        for (const JumpId id : sc[s].jumps) {
            auto& targets = jumps[id].targets;
            if (targets.empty() || (targets.size() < 2 && targets.begin()->second != Proof::Guess)) continue;
            for (auto t = targets.begin(); t != targets.end();) {
                // What was seen in play is code, whatever it looks like.
                if (t->second == Proof::Witnessed || !doomed(t->first)) {
                    ++t;
                    continue;
                }
                rejected.insert(t->first);
                t = targets.erase(t);
                rewalk(s);
                changed = true;
            }
        }
    }
    return changed;
}

/// Walk the code in order of doubt, counted as in `doubts`. But code that is never reached does not
/// speak against other code at all, and code after a call is only reached if the routine that is
/// called comes to its end, and needs everything that is needed for that.
/// If `without` is set, the targets of the jump there do not count.
///
/// A `Likely` target is only compared with code that needs less than the target itself. No way to
/// that code leads through the target, so leaving it out does not change what speaks against it,
/// and the order in which code was found does not matter.
Analyzer::Weighed Analyzer::by_doubt(std::optional<Loc> without) const {
    Weighed out;
    // A scope from one of its instructions on, or an edge out of it.
    struct Part {
        ScopeId scope;
        size_t at = 0;
        const Edge* edge = nullptr;
    };
    struct Way {
        ScopeId to;
        JumpId by;
        Loc at;
    };
    struct Level {
        std::vector<Part> sure;
        std::vector<Way> weigh;
    };
    std::map<uint32_t, Level> todo;
    for (const Func& x : f) {
        if (x.kind.tag != Kind::Routine && !x.retired) todo[x.guess ? GUESS << 12 : 0].sure.push_back({x.first()});
    }
    // The least doubt about an instruction that starts at an address, or that goes on there.
    FxMap<Loc, uint32_t> starts, inside;
    FxSet<FuncId> ended;
    std::map<FuncId, std::vector<Part>> waiting;
    // Whether the calls at an instruction have come back. If not, the part has to wait.
    const auto is_back = [&](Loc from, const Part& part) {
        bool all = true;
        for (const SiteId id : sc[part.scope].sites) {
            const Site& x = sites[id];
            const auto any = [&](const auto& test) { return std::any_of(x.callees.begin(), x.callees.end(), test); };
            // A call that was carried out at once has a result without that.
            if (x.loc != from || !any([&](FuncId g) { return sc[f[g].exit].entry.has_value(); })) continue;
            if (any([&](FuncId g) { return ended.contains(g); })) continue;
            for (const FuncId g : x.callees) waiting[g].push_back(part);
            all = false;
        }
        return all;
    };
    while (!todo.empty()) {
        const uint32_t n = todo.begin()->first;
        const uint32_t more = n % GUESS + 1 < GUESS ? n + 1 : n;
        Level level = std::move(todo.begin()->second);
        todo.erase(todo.begin());
        for (const Way& w : level.weigh) {
            const uint32_t* in = inside.get(w.at);
            const uint32_t* own = starts.get(w.at);
            const bool bad = in && (!own || *in < *own);
            if (bad) out.wrong.emplace(w.by, w.at);
            if ((!bad || stays(jumps[w.by].loc, w.at)) && w.to != NOBODY) level.sure.push_back({w.to});
        }
        while (!level.sure.empty()) {
            const Part part = level.sure.back();
            level.sure.pop_back();
            const ScopeId s = part.scope;
            const Scope& x = sc[s];
            const auto follow = [&](Loc from, ScopeId to, Loc at) {
                if (from == without) return;
                // As in `doubts`. What comes after a call of code that is not certain has to wait
                // for the end of it anyway.
                const Proof p = sc[to].unsure && !x.unsure ? Proof::Guess : proof_of(s, from, at);
                if (p == Proof::Likely && more > n && addr_of(at) < 0x8000) {
                    for (const JumpId id : x.jumps) {
                        if (jumps[id].loc == from && jumps[id].targets.contains(at)) todo[more].weigh.push_back({to, id, at});
                    }
                } else if (p == Proof::Guess) {
                    todo[n + GUESS].sure.push_back({to});
                } else if (p == Proof::Likely && more > n) {
                    todo[more].sure.push_back({to});
                } else {
                    level.sure.push_back({to});
                }
            };
            const auto leave = [&](const Edge& e) {
                const bool after = e.kind == EdgeKind::AfterCall || e.kind == EdgeKind::Return;
                if (!after || is_back(e.from, {s, 0, &e})) follow(e.from, e.to, sc[e.to].loc);
            };
            if (part.edge) {
                leave(*part.edge);
                continue;
            }
            if (x.loc == EXIT) {
                if (!ended.insert(x.func)) continue;
                const auto held = waiting.extract(x.func);
                if (!held.empty()) level.sure.insert(level.sure.end(), held.mapped().begin(), held.mapped().end());
                continue;
            }
            if (!x.entry || out.end.contains(s) || (part.at == 0 && out.start.contains(s))) continue;
            if (part.at == 0) out.start.insert(s, n);
            // A part that waited for the call before it only goes on if all of its calls are back.
            bool stopped_at_call = part.at > 0 && !is_back(x.instrs[part.at - 1].loc, part);
            for (size_t k = part.at; k < x.instrs.size() && !stopped_at_call; k++) {
                const Instr& i = x.instrs[k];
                if (!x.dead && i.addr() < 0x8000) {
                    starts.get_or(i.loc, [&] { return n; });
                    for (uint8_t b = 1; b < i.len; b++) inside.get_or(i.loc + b, [&] { return n; });
                }
                for (const SiteId site : x.sites) {
                    if (sites[site].loc != i.loc) continue;
                    for (const FuncId g : sites[site].callees) follow(i.loc, f[g].first(), f[g].entry);
                }
                stopped_at_call = k + 1 < x.instrs.size() && !is_back(i.loc, {s, k + 1});
            }
            if (stopped_at_call) continue;
            out.end.insert(s, n);
            for (const Edge& e : x.succ) leave(e);
            for (const JumpId id : x.jumps) {
                for (const auto& [at, _] : jumps[id].withheld) todo[more].weigh.push_back({NOBODY, id, at});
            }
        }
    }
    return out;
}

/// Leave out `Likely` targets that point into the middle of an instruction of code that needs
/// fewer of them on the way there. Whenever nothing else changes any more, all of them are judged
/// anew, also those that were left out before.
bool Analyzer::weigh_targets() {
    const Weighed all = by_doubt();
    bool changed = false;
    std::set<std::pair<Loc, Loc>> now;
    for (const auto& [id, at] : all.wrong) {
        Jump& j = jumps[id];
        const auto t = j.targets.find(at);
        if (t == j.targets.end() || stays(j.loc, at)) continue;
        j.withheld.insert_or_assign(at, t->second);
        j.targets.erase(t);
        now.emplace(j.loc, at);
        say_withheld(j);
        rewalk(j.scope);
        changed = true;
    }
    // All others come back, also if the way to their jump is not known at the moment.
    for (const JumpId id : live_jumps()) {
        Jump& j = jumps[id];
        std::erase_if(j.withheld, [&](const auto& t) {
            if (all.wrong.contains({id, t.first})) return false;
            j.targets.insert(t);
            rewalk(j.scope);
            changed = true;
            return true;
        });
    }
    for (const auto& x : now) left_out[x]++;
    return changed;
}

/// A target can decide itself about what speaks against it, for example by what the code there
/// stores. Then it would come and go forever, and there is no telling, so it stays.
bool Analyzer::stays(Loc jump, Loc target) const {
    const auto x = left_out.find({jump, target});
    return x != left_out.end() && x->second >= MAX_LEFT_OUT;
}

/// What `weigh_targets` left out stays out until it says otherwise, or until the jump no longer
/// leads there or certainly does.
void Analyzer::keep_out(Jump& j, Found& found) {
    std::erase_if(j.withheld, [&](auto& t) {
        const auto now = found.targets.find(t.first);
        if (now == found.targets.end()) return found.complete;
        if (now->second == Proof::Proven) return true;
        t.second = now->second;
        found.targets.erase(now);
        return false;
    });
}

/// Without these targets the list is not complete, and the listing says so.
void Analyzer::say_withheld(Jump& j) const {
    std::erase_if(j.withheld, [&](const auto& t) { return j.targets.contains(t.first); });
    const auto kept = std::count_if(j.targets.begin(), j.targets.end(), [&](const auto& t) {
        return t.second == Proof::Likely && stays(j.loc, t.first);
    });
    const auto say = [&](size_t n, const std::string& what) {
        // The number can have changed since it was said last.
        if (const size_t end = j.problem ? j.problem->find(what) : std::string::npos; end != std::string::npos) {
            const size_t before = j.problem->rfind("; ", end);
            const size_t from = before == std::string::npos ? 0 : before;
            j.problem->erase(from, end + what.size() - from);
            if (from == 0 && j.problem->starts_with("; ")) j.problem->erase(0, 2);
            if (j.problem->empty()) j.problem.reset();
        }
        if (n == 0) return;
        j.complete = false;
        j.problem = (j.problem ? *j.problem + "; " : "") + std::format("{} {}", n, what);
    };
    say(j.withheld.size(), "left out that would start inside instructions of better code");
    say(static_cast<size_t>(kept), "may start inside instructions of better code");
}

std::vector<JumpId> Analyzer::live_jumps() const {
    std::vector<JumpId> out;
    for (const ScopeId s : live_scopes()) {
        out.insert(out.end(), sc[s].jumps.begin(), sc[s].jumps.end());
    }
    return out;
}

/// The computed jump or call at an instruction of a scope, if it is one.
const Jump* Analyzer::jump_at(ScopeId s, Loc at) const {
    for (const JumpId id : sc[s].jumps) {
        if (jumps[id].loc == at && jumps[id].kind != JumpKind::Code) return &jumps[id];
    }
    return nullptr;
}

/// How certain it is that the instruction at `from` leads to `to`.
Proof Analyzer::proof_of(ScopeId s, Loc from, Loc to) const {
    // A scope that was walked too often still leads where its jump went the last time. If that is not
    // known any more, nothing says that it is right.
    bool outdated = false;
    for (const JumpId id : sc[s].jumps) {
        if (jumps[id].loc != from) continue;
        const auto t = jumps[id].targets.find(to);
        if (t != jumps[id].targets.end()) return t->second;
        outdated = sc[s].end.tag == End::GaveUp && jumps[id].kind != JumpKind::Code;
    }
    return outdated ? Proof::Guess : Proof::Proven;
}

/// The doubt about code that starts somewhere from `from` to `to`, if it can be
/// relied on at least as much as a jump. The table of that jump cannot be there.
std::optional<uint32_t> Analyzer::code_starts(Loc from, Loc to, JumpId seen_by) const {
    const uint32_t* mine = doubt.get(jumps[seen_by].scope);
    std::optional<uint32_t> best;
    if (!mine) return best;
    for (Loc at = from; at <= to; at++) {
        const uint32_t* known = start_doubt.get(at);
        if (known && *known <= *mine && (!best || *known < *best)) best = *known;
    }
    return best;
}

/// Whether code that is no guess starts somewhere from `from` on and is over before `at`. If it
/// went on there, it would be what ends a table.
bool Analyzer::routine_before(Loc from, Loc at, JumpId seen_by) const {
    const auto code = code_starts(from, at - 1, seen_by);
    if (!code || *code >= GUESS || code_starts(at, at + 1, seen_by)) return false;
    for (Loc x = from; x < at; x++) {
        const Loc* end = start_end.get(x);
        if (end && *end > at) return false;
    }
    return true;
}

/// Whether code starts somewhere from `from` to `to` that is there without any target of this
/// jump, and that can be relied on at least as much as the jump.
bool Analyzer::code_without(Loc from, Loc to, JumpId id) const {
    const Weighed known = by_doubt(jumps[id].loc);
    const uint32_t* mine = known.end.get(jumps[id].scope);
    if (!mine || *mine >= GUESS) return false;
    const auto live = live_scopes();
    return std::any_of(live.begin(), live.end(), [&](ScopeId s) {
        if (sc[s].loc < from || sc[s].loc > to || sc[s].dead) return false;
        const uint32_t* d = known.start.get(s);
        return d && *d <= *mine;
    });
}

/// Evaluate every computed address in the scope that uses it. Returns whether the
/// code around any of them has to be walked again.
bool Analyzer::find_pointers(Values& v) {
    bool changed = false;
    const bool grown = !(call_stack == stack_then);
    stack_then = call_stack;
    FxMap<E, PMap> by_address;
    FxSet<E> wide, fleeting, halved;
    FxMap<Key, FxSet<E>> stored;
    FxMap<FuncId, FxSet<E>> led_elsewhere;
    for (const ScopeId s : live_scopes()) {
        std::vector<E> addrs;
        for (const auto* list : {&sc[s].wild, &sc[s].wild_reads}) {
            for (const auto& [_, e] : *list) addrs.push_back(e);
        }
        for (const Settled& x : sc[s].settled) addrs.push_back(x.addr);
        sort_unique(addrs);
        if (addrs.empty()) continue;
        if (out_of_time()) return changed;
        for (const E addr : addrs) {
            Pointer& p = pointers[{s, addr}];
            Ranges now = v.reach(s, addr);
            // No program could return from a stack that only keeps half of an address.
            const bool on_stack = ar.is_stack_addr(addr);
            const auto halves = [&](const Ranges& reach) { return !on_stack && can_halve(*rom, reach); };
            if (now != p.reach || grown) {
                uint8_t& times = moved[{s, addr}];
                // Later passes know more, so this can shrink. Only if it also grows
                // again and again, that would go on forever.
                Ranges both = p.reach;
                both.merge(now);
                if (times >= 4) now = both;
                times += both != p.reach && times < 4;
                PMap cells;
                // An estimate counts if it is narrow enough to mean something.
                const bool narrow = !now.empty() && now.few();
                if (narrow) {
                    const bool too_far = now.leaves_work_ram();
                    for (const auto& r : now.runs()) {
                        for (uint32_t x = std::max<uint32_t>(r.first, 0x8000); x <= r.last; x++) {
                            if (now.contains(static_cast<uint16_t>(x)) && !(too_far && Rom::in_copy(static_cast<uint16_t>(x))))
                                cells.insert(plain_cell(static_cast<uint16_t>(x)), {1, 0});
                        }
                    }
                }
                std::optional<uint16_t> only;
                if (now.size() == 1 && now.certain()) only = now.min();
                // A program that overwrote its own return addresses would not get
                // far, so what only might point to the stack does not.
                PMap others = cells;
                call_stack.each([&](Key k, int size, Content) { others.erase(k, size); });
                if (!only && !others.empty()) cells = std::move(others);
                if (only != p.only || narrow != p.narrow || !(cells == p.cells) || can_lose(*rom, now, opt.cgb) != can_lose(*rom, p.reach, opt.cgb) ||
                    halves(now) != halves(p.reach)) {
                    changed = true;
                    rewalk(s);
                    led_elsewhere[sc[s].func].insert(addr);
                }
                p = {std::move(now), narrow, only, std::move(cells)};
            }
            by_address[addr].overlay(p.cells);
            if (!p.narrow) wide.insert(addr);
            if (can_lose(*rom, p.reach, opt.cgb)) fleeting.insert(addr);
            if (halves(p.reach)) halved.insert(addr);
        }
        for (const auto& [addr, val] : sc[s].wild_values) {
            const Pointer* p = pointers.get({s, addr});
            if (!p || p->only) continue;
            const E e = ar.eval(val);
            p->cells.each([&](Key k, int size, Content) {
                for (Key n = 0; n < Key{1} << size; n++) stored[k + n].insert(e);
            });
        }
    }
    leads = {leads.banks, std::move(by_address), std::move(wide), {}, std::move(fleeting), std::move(halved)};
    for (const auto& [_, cells] : leads.to) leads.all.overlay(cells);
    for (const auto& [k, vals] : stored) {
        auto& old = loose[k];
        for (const E e : vals) {
            if (contains(old, e)) continue;
            old.push_back(e);
            changed = true;
        }
    }
    // After a store through such a pointer, what other cells hold may have to be given
    // up now, where paths meet and where something is stored.
    for (const auto& [id, addrs] : led_elsewhere) {
        for (const ScopeId s : f[id].scopes) {
            const auto from = arrivals(s);
            const bool affected = std::any_of(from.begin(), from.end(), [&](const Edge* e) {
                return std::any_of(addrs.begin(), addrs.end(), [&](E x) { return e->state.mem.get(SYM | x).has_value(); });
            });
            if (affected) rewalk(s);
        }
    }
    if (use_handlers(Handlers{handlers.writers, handlers.cells, handlers.registers, {}, handlers.enabled})) changed = true;
    if (changed) forget_runs();
    return changed;
}

/// The stack pointer, if it is a symbol for what several ways or a call have made of it.
std::optional<E> Analyzer::loose_stack(E sp) const {
    if (!ar.is_stack_addr(sp) || ar.node(*ar.base_offset(sp).first).op == Op::In) return std::nullopt;
    return sp;
}

/// The stack pointer at the start of scope `s`, if all ways there agree and there is no RAM. What
/// is pushed under a symbol is what is popped again, and that would be wrong there. In RAM it is
/// the same anyway. The summary of a routine has to count from its own stack pointer.
std::optional<uint16_t> Analyzer::stack_of(ScopeId s) const {
    const Stack* known = stacks.get(s);
    if (!known || !sc[s].entry || sc[s].entry->r[reg::SP] != known->sp || origin(sc[s].func).routine) return std::nullopt;
    if (known->reach.size() != 1 || !known->reach.certain()) return std::nullopt;
    const uint16_t sp = known->reach.min();
    for (int n = 1; n <= STACK_ROOM; n++) {
        if (!can_hold_stack(*rom, static_cast<uint16_t>(sp - n), opt.cgb)) return sp;
    }
    return std::nullopt;
}

State Analyzer::start_of(ScopeId s) {
    State st = *sc[s].entry;
    if (const auto sp = stack_of(s)) st.r[reg::SP] = ar.k(*sp);
    return st;
}

/// Work out where the stack can be where that depends on the way. Returns whether a scope has to be
/// walked again.
bool Analyzer::find_stacks(Values& v) {
    bool changed = false;
    doubtful_pushes.clear();
    doubtful_returns.clear();
    // Whether one of the places keeps what is pushed there, and whether one does not.
    struct Kinds {
        bool kept = false, lost = false;
    };
    const auto places = [&](ScopeId s, E at) {
        const Ranges reach = v.reach(s, at);
        Kinds out;
        for (const auto& r : reach.runs()) {
            for (uint32_t x = r.first; x <= r.last && !(out.kept && out.lost); x++) {
                const uint16_t cell = static_cast<uint16_t>(x);
                if (!reach.contains(cell)) continue;
                // No program could return from a stack that only keeps half of an address.
                (can_hold_stack(*rom, cell, opt.cgb) || rom->keeps_half(cell) ? out.kept : out.lost) = true;
            }
        }
        // An estimate is too wide, and all addresses mean that nothing is known. If the stack could be
        // in RAM then, it is.
        if (out.kept && (!reach.certain() || reach.size() == 0x10000)) out.lost = false;
        return out;
    };
    for (const ScopeId s : live_scopes()) {
        if (out_of_time()) return changed;
        if (const auto sp = loose_stack(sc[s].entry->r[reg::SP])) {
            const auto before = stack_of(s);
            Ranges now = v.reach(s, *sp);
            Stack& known = stacks[s];
            // Like a pointer in `find_pointers`, it must not go back and forth forever.
            if (known.sp == *sp && !(now == known.reach)) {
                if (known.times >= 4) now.merge(known.reach);
                else known.times++;
            }
            known.sp = *sp;
            known.reach = std::move(now);
            if (stack_of(s) != before) {
                rewalk(s);
                changed = true;
            }
        }
        for (const auto& [at, addr] : sc[s].pushed) {
            if (!doubtful_pushes.contains(at) && places(s, addr).lost) doubtful_pushes.insert(at);
        }
        for (const auto& [at, addr, read] : sc[s].popped) {
            const Kinds low = places(s, addr), high = places(s, ar.bin(Op::Add16, addr, ar.k(1)));
            // If all of it is in ROM, what is there is known. Otherwise pushes can be missing.
            if ((low.lost || high.lost) && (!read || low.kept || high.kept)) doubtful_returns.emplace(s, at);
        }
    }
    return changed;
}

/// A return only finds what was pushed if that was in RAM. If the stack can be somewhere else, too,
/// there can be more targets than those.
void Analyzer::doubt_stacks() {
    for (const JumpId id : live_jumps()) {
        Jump& j = jumps[id];
        if (!doubtful_returns.contains({j.scope, j.loc})) continue;
        for (auto& [_, proof] : j.targets) proof = std::max(proof, Proof::Likely);
        j.complete = false;
    }
}

/// Certain code that ends with a call from which no way back was followed, although there can be one:
/// no target was found, or not everything is known about where the routine goes.
std::vector<ScopeId> Analyzer::find_cut_calls() const {
    std::vector<ScopeId> out;
    for (const ScopeId s : live_scopes()) {
        const Scope& x = sc[s];
        if (x.dead || x.instrs.empty() || !certain.contains(s)) continue;
        const Instr& call = x.instrs.back();
        const Flow flow = call.flow();
        if (flow.kind != Flow::Call && flow.kind != Flow::CallIf) continue;
        // Behind it can be the table that the routine reads, and no code.
        const bool known = is_banked(call.loc) || !in_switchable(flow.to);
        if (known && behind_call(loc(bank_of(call.loc), flow.to)).what == Behind::Addresses) continue;
        // The routine can also be walked in here.
        const auto within = [&](Ctx ctx) {
            while (ctx != 0 && !(frames[ctx].parent == x.ctx && frames[ctx].site == call.loc)) ctx = frames[ctx].parent;
            return ctx != 0;
        };
        const Loc behind = beside(call.loc, call.next_addr());
        bool open = false, back = false;
        for (const ScopeId y : f[x.func].scopes) {
            if (sc[y].dead || (y != s && !within(sc[y].ctx))) continue;
            open = open || open_end(y, open_ends);
            back = back || std::any_of(sc[y].succ.begin(), sc[y].succ.end(), [&](const Edge& e) {
                return sc[e.to].ctx == x.ctx && sc[e.to].loc == behind;
            });
        }
        if (open && !back) out.push_back(s);
    }
    std::sort(out.begin(), out.end(), [&](ScopeId a, ScopeId b) { return sc[a].instrs.back().loc < sc[b].instrs.back().loc; });
    return out;
}

/// Whether the checks and masks in the code let no other values through than those that were found,
/// whoever comes here and whatever is stored in the cells.
bool Analyzer::has_every_value(const Jump& j) const {
    const auto& found = (j.by_sets ? *j.by_sets : j.solved->result).rows;
    // Which bank is selected only matters for addresses in one.
    const bool banked = std::any_of(found.begin(), found.end(), [](const auto& r) { return in_switchable(r.first[0]); });
    const std::array trees{j.dest, j.bank};
    const auto rows = rows_of_checks(std::span(trees).first(banked ? 2 : 1), j.conds, false, true);
    return rows && std::all_of(rows->begin(), rows->end(), [&](const Row& r) {
        return std::any_of(found.begin(), found.end(), [&](const auto& x) { return x.first[0] == r[0] && (!banked || x.first[1] == r[1]); });
    });
}

/// Behind such a call there can be other callers of any routine, and other stores to any cell. So a list
/// that depends on those does not have everything.
void Analyzer::doubt_callers() {
    const auto cut = find_cut_calls();
    if (cut.empty()) return;
    // What it calls can be cut off itself. The place where that begins says more.
    const auto begins = std::find_if(cut.begin(), cut.end(), [&](ScopeId s) {
        const Jump* j = jump_at(s, sc[s].instrs.back().loc);
        return j && j->targets.empty();
    });
    const Loc first = sc[begins == cut.end() ? cut.front() : *begins].instrs.back().loc;
    std::set<FuncId> inside;
    for (const ScopeId s : cut) inside.insert(sc[s].func);
    for (const JumpId id : live_jumps()) {
        Jump& j = jumps[id];
        if (!j.solved || !j.complete) continue;
        const Deps& from = j.solved->deps;
        // In the same routine, the way on can lead back to where paths meet.
        const bool depends = j.by_sets || !from.funcs.empty() || !from.cells.empty() ||
                             std::any_of(from.scopes.begin(), from.scopes.end(), [&](ScopeId s) { return inside.contains(sc[s].func); });
        if (depends && !has_every_value(j)) j.cut_at = first;
    }
}

/// What was seen in play is a fact, whatever the analysis thinks of it.
void Analyzer::add_witnessed(Jump& j) const {
    const auto seen = opt.witnesses.find(j.loc);
    if (seen == opt.witnesses.end()) return;
    for (const Loc to : seen->second) {
        const auto [at, fresh] = j.targets.emplace(to, Proof::Witnessed);
        if (!fresh && at->second != Proof::Proven) at->second = Proof::Witnessed;
        if (fresh) j.complete = false;
    }
}

/// Going back along the paths stops where there are too many. Take what was found until then,
/// and for the ways that are left the values that their symbols have anywhere.
std::optional<Solved> Analyzer::finish(Values& v, JumpId id) {
    const Solved& r = jumps[id].solved->result;
    if (r.rest.empty() || r.rest_lost) return std::nullopt;
    Solved out = r;
    out.rest.clear();
    out.stuck.clear();
    out.truncated = false;
    // The same trees again are another way there, unless only one of them depends on a loop.
    std::map<std::pair<std::array<E, 3>, bool>, Conds> todo;
    for (const auto& [slots, conds, some_round] : r.rest) {
        const auto [at, fresh] = todo.emplace(std::pair(slots, some_round), conds);
        // Only what both ways agree on.
        if (!fresh) std::erase_if(at->second, [&](const auto& c) { return !contains(conds, c); });
    }
    std::set<Row> steady;
    for (const auto& [row, _] : r.rows) {
        if (!r.rounds.contains(row)) steady.insert(row);
    }
    for (const auto& [way, conds] : todo) {
        const auto& [slots, some_round] = way;
        if (out_of_time()) return std::nullopt;
        const Solved s = v.solve(id, slots[0], slots[1], conds, ar.is(slots[2], 0) ? std::nullopt : std::optional(slots[2]));
        out.truncated = out.truncated || s.truncated || s.rows.empty();
        out.half_changed |= s.half_changed;
        if (out.rows.size() + s.rows.size() > 4096) return std::nullopt;
        for (const auto& [row, unlimited] : s.rows) {
            const auto [at, fresh] = out.rows.emplace(row, unlimited);
            if (!fresh) at->second = at->second && unlimited;
            (some_round ? out.rounds : steady).insert(row);
        }
    }
    std::erase_if(out.rounds, [&](const Row& row) { return steady.contains(row); });
    return out;
}

/// Work out where computed pointers lead, and try again on jumps that could not be
/// evaluated path by path.
bool Analyzer::follow_pointers() {
    Values v(*this, stores());
    struct Note {
        Analyzer& a;
        const Values& v;
        ~Note() {
            a.given_up = v.given_up;
            a.less_exact = v.less_exact.size();
            a.less_exact_passes += a.less_exact > 0;
        }
    } note{*this, v};
    v.spread();
    bool changed = find_pointers(v);
    changed |= find_enabled(v);
    changed |= find_stacks(v);
    for (const JumpId id : live_jumps()) {
        if (out_of_time()) return true;
        {
            Jump& j = jumps[id];
            j.by_sets.reset();
            if (!j.solved) continue;
            const Solved& r = j.solved->result;
            if (!r.truncated && r.stuck.empty() && !j.targets.empty()) continue;
        }
        // If a counter ends a loop, they have every round of it: see `Solved::any_round`.
        const auto from_sets = [&](E bank) {
            Solved out = v.solve(id, jumps[id].dest, bank, jumps[id].conds);
            const Solved& paths = jumps[id].solved->result;
            for (const auto& [row, _] : out.rows) {
                if (paths.any_round && (paths.rounds.contains(row) || !paths.rows.contains(row))) out.rounds.insert(row);
            }
            return out;
        };
        Solved solved = from_sets(jumps[id].bank);
        if (solved.rows.empty()) {
            if (auto finished = finish(v, id)) solved = std::move(*finished);
        }
        // Sometimes only the bank is not known, and it is known where the table is. Nearly all
        // calls leave the bank as it was, so then it is the one from before them.
        std::optional<uint16_t> one_bank;
        if (solved.rows.empty() && opt.guess && !ar.as_const(jumps[id].bank)) {
            const auto slot = table_read(jumps[id].dest);
            const auto banks = slot && table_base(*slot) ? selected_banks(jumps[id].bank, true, true) : std::vector<uint16_t>();
            if (banks.size() == 1) {
                solved = from_sets(ar.k(banks[0]));
                if (!solved.rows.empty()) one_bank = rom->effective_bank(banks[0]);
                // This does not make the search complete.
                solved.truncated = jumps[id].solved->result.truncated;
                solved.stuck = jumps[id].solved->result.stuck;
            }
        }
        keep_stored_together(id, solved);
        if (solved.rows.empty()) {
            // The list can be from an earlier pass that knew less.
            jumps[id].complete = false;
            // The other stack can be anywhere, but what a program puts on a stack
            // for a new task is no secret.
            if (!jumps[id].switched || !opt.guess || !certain.contains(jumps[id].scope)) continue;
            for (const auto& [to, bank] : v.planted(jumps[id])) {
                const bool fresh = jumps[id].targets.emplace(to, Proof::Guess).second;
                jumps[id].latest.emplace(to, Proof::Guess);
                if (!jumps[id].planted[to].set(bank) && !fresh) continue;
                changed = true;
                rewalk(jumps[id].scope);
            }
            continue;
        }
        Found found = find_targets(id, solved, one_bank);
        Jump& j = jumps[id];
        // What is left out is still found, so that is noted before.
        note_search(j, found, solved);
        keep_out(j, found);
        const size_t n = j.targets.size();
        // A search along the paths that did not get to its end can have found values that the
        // address never has: a loop that looks for the end of a text could stop anywhere.
        size_t gone = 0;
        if (found.fits && j.solved->result.truncated) {
            j.by_sets = std::make_unique<const Solved>(solved);
            gone = j.keep_only(found.targets);
        }
        j.targets.insert(found.targets.begin(), found.targets.end());
        if (!solved.truncated || one_bank) j.problem = std::move(found.problem);
        j.complete = found.all;
        j.only_index = found.only_index;
        add_witnessed(j);
        say_withheld(j);
        if (gone > 0 || j.targets.size() > n) {
            changed = true;
            rewalk(j.scope);
        }
    }
    return changed;
}

/// Take out the targets that are not among these, unless that has happened too often. Returns
/// how many there were.
size_t Jump::keep_only(const Targets& found) {
    if (revised >= MAX_REVISED) return 0;
    const size_t gone = std::erase_if(targets, [&](const auto& t) {
        const bool out = !found.contains(t.first);
        if (out) taken_out[t.first]++;
        return out;
    });
    if (gone > 0) revised++;
    return gone;
}

/// Remember what a search said about the targets of a jump, for `review_targets`.
void Analyzer::note_search(Jump& j, const Found& found, const Solved& s) const {
    for (const auto& [to, proof] : found.targets) {
        const auto [at, fresh] = j.latest.emplace(to, proof);
        if (!fresh) at->second = std::min(at->second, proof);
    }
    // If nothing that it found can be right, something is wrong with the search.
    if (!found.complete || found.targets.empty()) return;
    std::set<Loc> values;
    for (const auto& [r, _] : s.rows) values.insert(loc(rom->effective_bank(r[1]), r[0]));
    for (const auto& [to, _] : j.targets) {
        if (!values.contains(to)) j.ruled_out.insert(to);
    }
}

/// Early searches know less: where a table ends, or what else is stored in a cell. So what they
/// said about a target only counts as long as the last ones say the same. If one of those tried
/// every value and the target is none of them, it is wrong. If not, it can still be right, but
/// nothing speaks for it any more. Then it counts as `Jump::UNCONFIRMED` at most, and the list is
/// not complete.
///
/// All targets are judged anew whenever nothing else changes any more. What is taken back can
/// decide itself about what the next search finds. Then it would come and go forever, so after a
/// few times that is all it can count as.
bool Analyzer::review_targets() {
    bool changed = false;
    for (const JumpId id : live_jumps()) {
        Jump& j = jumps[id];
        // For an instruction in RAM every search does that, and what keeps changing is a guess.
        if (j.kind == JumpKind::Code) continue;
        for (auto t = j.targets.begin(); t != j.targets.end();) {
            const auto [to, listed] = *t;
            if (listed == Proof::Witnessed) {
                ++t;
                continue;
            }
            const bool outdated = j.is_outdated(*t), restless = j.keeps_changing(to);
            // What an earlier search said counts as `UNCONFIRMED` at most, but not less because the
            // last one still guesses it. Else a target that it does not find would count more.
            Proof mark = std::max(listed, Jump::UNCONFIRMED);
            if (!outdated) mark = std::min(mark, restless ? std::max(j.latest.at(to), Jump::UNCONFIRMED) : j.latest.at(to));
            // Only what was taken back here can become more certain again.
            if (!j.taken_back.contains(to)) mark = std::max(mark, listed);
            const bool wrong = outdated && j.ruled_out.contains(to) && !restless;
            const bool gone = wrong || (mark == Proof::Guess && !opt.guess);
            if ((outdated || restless) && !wrong) j.complete = false;
            if (gone || mark > listed) j.taken_back[to]++;
            changed = changed || gone || mark != listed;
            if (gone) {
                t = j.targets.erase(t);
                rewalk(j.scope);
            } else {
                t->second = mark;
                ++t;
            }
        }
    }
    return changed;
}

/// What the symbols of one routine stand for, as far as they only pass on something else.
/// Two symbols that get their values from each other and one from outside always hold the
/// one from outside. Assume that of all of them, then drop what contradicts it.
struct Analyzer::Meanings {
    struct Of {
        std::array<std::optional<E>, NREG> r;
        /// Nothing is said yet about cells that are missing here.
        PMap cells;
        bool operator==(const Of&) const = default;
    };
    Analyzer& a;
    FuncId func;
    std::vector<ScopeId> scopes;
    FxMap<ScopeId, Of> of;

    /// What a tree stands for, or nothing if that is not known yet.
    std::optional<E> tree(E e) const {
        e = a.ar.eval(e);
        const Node n = a.ar.node(e);
        const Of* there = n.op == Op::Phi && n.c == 0 ? of.get(n.a) : nullptr;
        if (!there) return e;
        if (n.b < NREG) return (a.sc[n.a].phi_regs >> n.b & 1) != 0 ? there->r[n.b] : std::optional(e);
        if (!a.sc[n.a].phi_cells.contains(n.b)) return e;
        const auto c = there->cells.get(n.b);
        return c ? std::optional(a.value_of(func, n.b, *c)) : std::nullopt;
    }
    /// The same for the content of a block. Calls `f(key, size, content or nothing)`.
    template <class F>
    void block(Key k, int size, PMap::Maybe c, F&& f) const {
        if (!c) return f(k, size, PMap::Maybe(UNTOUCHED));
        if (c->kind == static_cast<uint32_t>(Op::Phi)) {
            const Of* there = of.get(c->id);
            if (!there) return f(k, size, c);
            a.sc[c->id].phi_cells.within(k, size, [&](Key k2, int n, PMap::Maybe symbol) {
                if (!symbol) return f(k2, n, c);
                there->cells.within(k2, n, f);
            });
            return;
        }
        if (c->kind != 0) return f(k, size, c);
        const auto e = tree(c->id);
        if (!e) return f(k, size, PMap::Maybe());
        if (size > 0) return f(k, size, PMap::Maybe(Content{0, *e}));
        f(k, size, PMap::Maybe(*e == a.value(func, {}, k) ? UNTOUCHED : content_of(a.ar, k, *e)));
    }
    /// What the symbols of `s` stand for, going by the others.
    Of look(ScopeId s) const {
        const Scope& x = a.sc[s];
        const Content own{static_cast<uint32_t>(Op::Phi), s};
        std::vector<const State*> states;
        for (const Edge* e : a.arrivals(s)) states.push_back(&e->state);
        if (a.at_entry(x)) states.push_back(&a.f[x.func].init);
        Of out;
        for (Key r = 0; r < NREG; r++) {
            if ((x.phi_regs >> r & 1) == 0) continue;
            const E mine = a.ar.sym(Op::Phi, s, r, 0);
            for (const State* st : states) {
                const auto e = tree(st->r[r]);
                if (!e || *e == mine || out.r[r] == e) continue;
                if (out.r[r]) {
                    out.r[r] = mine;
                    break;
                }
                out.r[r] = e;
            }
        }
        std::vector<std::pair<Block, bool>> parts, next;  // and whether anything is said
        x.phi_cells.each([&](Key k, int size, Content) { parts.push_back({{k, size, {}}, false}); });
        for (const State* st : states) {
            next.clear();
            for (const auto& [part, said] : parts) {
                if (said && part.content == own) {
                    next.push_back({part, said});
                    continue;
                }
                st->mem.within(part.key, part.size, [&](Key k, int size, PMap::Maybe c) {
                    block(k, size, c, [&](Key k2, int n, PMap::Maybe v) {
                        if (!v || *v == own || (said && *v == part.content))
                            return next.push_back({{k2, n, part.content}, said});
                        next.push_back({{k2, n, said ? own : *v}, true});
                    });
                });
            }
            std::swap(parts, next);
        }
        for (const auto& [part, said] : parts) {
            if (said) out.cells.put(part.key, part.size, part.content);
        }
        return out;
    }
    /// Returns whether the result is consistent.
    bool find() {
        constexpr int MAX_ROUNDS = 12;
        for (const ScopeId s : scopes) of.insert(s, {});
        for (int round = 0; round < MAX_ROUNDS; round++) {
            bool changed = false;
            for (const ScopeId s : scopes) {
                Of now = look(s);
                Of& then = *of.get(s);
                if (now == then) continue;
                then = std::move(now);
                changed = true;
            }
            if (!changed) return true;
        }
        return false;
    }
};

/// Cells hold a tree or say which symbol they are.
E Analyzer::value_of(FuncId func, Key k, Content c) { return c == UNTOUCHED ? value(func, {}, k) : tree_of(ar, k, c); }

/// Turn symbols back into plain values if they only ever stand for one.
bool Analyzer::simplify() {
    bool changed = false;
    // Only what is new since the last time.
    const uint64_t before = std::exchange(simplified_at, walks);
    std::map<FuncId, std::vector<ScopeId>> with_symbols;
    std::set<FuncId> fresh;
    for (const ScopeId s : live_scopes()) {
        const Scope& x = sc[s];
        if (x.changed_at >= before) fresh.insert(x.func);
        if ((x.phi_regs == 0 && x.phi_cells.empty()) || x.unstuck >= 3 || x.walks > RESTLESS) continue;
        with_symbols[x.func].push_back(s);
    }
    for (auto& [func, scopes] : with_symbols) {
        if (!fresh.contains(func)) continue;
        std::sort(scopes.begin(), scopes.end(),
                  [&](ScopeId a, ScopeId b) { return std::pair(sc[a].order, a) < std::pair(sc[b].order, b); });
        Meanings m{*this, func, std::move(scopes), {}};
        if (!m.find()) continue;
        for (const ScopeId s : m.scopes) {
            Scope& x = sc[s];
            const Meanings::Of& now = *m.of.get(s);
            const Content own{static_cast<uint32_t>(Op::Phi), s};
            uint32_t regs = 0;
            for (Key r = 0; r < NREG; r++) {
                if (now.r[r] && *now.r[r] != ar.sym(Op::Phi, s, r, 0)) regs |= 1u << r;
            }
            std::vector<Block> cells;
            now.cells.each([&](Key k, int size, Content c) {
                if (c != own) cells.push_back({k, size, c});
            });
            if (regs == 0 && cells.empty()) continue;
            // The parents say so themselves only once they have been walked again.
            for (const ScopeId p : x.parents) {
                for (Edge& e : sc[p].succ) {
                    if (e.to != s) continue;
                    for (Key r = 0; r < NREG; r++) {
                        if ((regs >> r & 1) != 0) e.state.r[r] = *now.r[r];
                    }
                    for (const Block& b : cells) {
                        if (b.content == UNTOUCHED) {
                            e.state.mem.erase(b.key, b.size);
                        } else {
                            e.state.mem.put(b.key, b.size, b.content);
                        }
                    }
                }
            }
            x.unstuck++;
            x.phi_regs &= ~regs;
            for (const Block& b : cells) x.phi_cells.erase(b.key, b.size);
            enqueue(s);
            changed = true;
        }
    }
    return changed;
}

bool Analyzer::still_valid(const Jump::Cached& c, const Stores& all) const {
    if (c.result.assumed && c.result.halts != waiting().size()) return false;
    for (const ScopeId s : c.deps.scopes) {
        if (sc[s].changed_at > c.at) return false;
    }
    for (const FuncId g : c.deps.funcs) {
        if (f[g].changed_at > c.at) return false;
    }
    for (const auto& [k, n] : c.deps.cells) {
        if (uses_of(k, all) != n) return false;
    }
    for (const auto& [k, version] : c.deps.words) {
        if (neighbors.version(k) != version) return false;
    }
    return true;
}

/// A jump in RAM gets its address from two cells. Taken one by one, any two values
/// they ever have make an address, so look at which ones the program stores
/// together. What is stored along with another instruction than a jump does not
/// count. Leaves `solved` alone if that is not known.
void Analyzer::keep_stored_together(JumpId id, Solved& solved) const {
    const Jump& j = jumps[id];
    const uint16_t at = addr_of(j.loc);
    if (j.kind != JumpKind::Vector || at < 0x8000 || at > 0xFFFC) return;
    const auto& instrs = sc[j.scope].instrs;
    const auto here = std::find_if(instrs.begin(), instrs.end(), [&](const Instr& i) { return i.loc == j.loc; });
    if (here == instrs.end() || here->len != 3) return;
    const uint8_t code = here->op;
    std::array<Key, 3> cells;
    for (uint16_t n = 0; n < 3; n++) cells[n] = plain_cell(static_cast<uint16_t>(at + n));
    for (size_t n = 1; n < 3; n++) {
        const auto* vals = run_writes.get(cells[n]);
        if (vals && std::any_of(vals->begin(), vals->end(), [](uint8_t v) { return v != 0; })) return;
    }
    std::set<uint16_t> whole;
    std::array<std::set<uint16_t>, 2> all, alone;
    bool half_guessed = false;
    using Stored = std::array<std::optional<E>, 3>;
    // Returns false if one of the halves can be anything. `later` is the instruction that is
    // stored there next, if it is.
    const auto note = [&](const Stored& stored, bool guess, std::optional<E> later) {
        if (!stored[1] && !stored[2]) return true;
        const auto op = stored[0] ? ar.number(*stored[0]) : std::nullopt;
        const auto then = later ? ar.number(*later) : std::nullopt;
        if (op && *op != code && (!later || (then && *then != code))) return true;
        std::array<std::optional<uint16_t>, 2> half;
        for (size_t n = 0; n < 2; n++) {
            if (!stored[n + 1]) continue;
            half[n] = ar.number(*stored[n + 1]);
            // Restoring what was there before adds nothing.
            const Node x = ar.node(ar.eval(*stored[n + 1]));
            const bool restored = x.op == Op::In && x.b == cells[n + 1];
            // Half an address from code that is only a guess, or one that is not known, is no
            // reason to doubt the ones that the rest of the program stores. It is only mentioned.
            if (guess && !restored && (!stored[2 - n] || !half[n])) {
                half_guessed = true;
                return true;
            }
            if (!half[n] && !restored) return false;
            if (half[n]) all[n].insert(*half[n]);
        }
        if (half[0] && half[1]) whole.insert(static_cast<uint16_t>(*half[1] << 8 | *half[0]));
        else if (half[0]) alone[0].insert(*half[0]);
        else if (half[1]) alone[1].insert(*half[1]);
        return true;
    };
    for (const ScopeId s : live_scopes()) {
        Stored stored;
        const bool guess = !real.contains(s);
        for (const auto& [k, e] : sc[s].writes) {
            for (size_t n = 0; n < 3; n++) {
                if (k != cells[n]) continue;
                // The next version begins where something is stored again.
                if (stored[n]) {
                    if (!note(stored, guess, n == 0 ? std::optional(e) : std::nullopt)) return;
                    stored = {};
                }
                stored[n] = e;
            }
        }
        if (!note(stored, guess, std::nullopt)) return;
    }
    if (whole.empty()) return;
    for (const uint16_t lo : alone[0]) {
        for (const uint16_t hi : all[1]) whole.insert(static_cast<uint16_t>(hi << 8 | lo));
    }
    for (const uint16_t hi : alone[1]) {
        for (const uint16_t lo : all[0]) whole.insert(static_cast<uint16_t>(hi << 8 | lo));
    }
    std::erase_if(solved.rows, [&](const auto& row) { return !whole.contains(row.first[0]); });
    solved.half_guessed = half_guessed;
}

/// Whether only guessed code stores the address `to` in the jump `j` in RAM, or half of it.
bool Analyzer::only_guessed(const Jump& j, Loc to) const {
    const uint16_t at = addr_of(j.loc);
    if (j.kind != JumpKind::Vector || at < 0x8000 || at > 0xFFFC) return false;
    const auto& instrs = sc[j.scope].instrs;
    const auto here = std::find_if(instrs.begin(), instrs.end(), [&](const Instr& i) { return i.loc == j.loc; });
    if (here == instrs.end() || here->len != 3) return false;
    const auto by_guess = [&](uint16_t a, unsigned v) {
        const RamByte* known = stored_in(a);
        return known && contains(known->guessed, static_cast<uint8_t>(v));
    };
    return by_guess(static_cast<uint16_t>(at + 1), addr_of(to) & 0xFF) || by_guess(static_cast<uint16_t>(at + 2), addr_of(to) >> 8);
}

/// Whether the jump `j` in RAM leads to `to` when it is reached for the first time: no code that
/// runs without it stores anything else there. Later it can be another address.
bool Analyzer::leads_there_first(const Jump& j, uint16_t to) const {
    FxSet<ScopeId> before;
    for (const auto& [s, _] : by_doubt(j.loc).start) before.insert(s);
    const StoredCode code = stored_code(nullptr, before);
    const auto is_only = [&](int n, unsigned v) {
        const auto x = code.bytes.find(static_cast<uint16_t>(addr_of(j.loc) + n));
        if (x == code.bytes.end()) return false;
        const RamByte& b = x->second;
        return !b.more && !b.cleared && (!b.zero || v == 0) && b.numbers == std::vector{static_cast<uint8_t>(v)};
    };
    return is_only(1, to & 0xFF) && is_only(2, to >> 8);
}

/// Where the jump `j` in RAM leads if it is up to certain code, and that has put only one address
/// there. This holds whatever a guess adds, and even if the search does not get to its end.
std::optional<Loc> Analyzer::put_there(const Jump& j) {
    const uint16_t at = addr_of(j.loc);
    if (j.kind != JumpKind::Vector || at < 0x8000 || at > 0xFFFC) return std::nullopt;
    const auto& instrs = sc[j.scope].instrs;
    const auto here = std::find_if(instrs.begin(), instrs.end(), [&](const Instr& i) { return i.loc == j.loc; });
    if (here == instrs.end() || here->len != 3) return std::nullopt;
    unsigned to = 0;
    bool guessed = false;
    for (const uint16_t n : {uint16_t{1}, uint16_t{2}}) {
        const RamByte* known = stored_in(static_cast<uint16_t>(at + n));
        if (!known || known->more || known->zero || known->cleared || known->numbers.size() != 1) return std::nullopt;
        to |= known->numbers[0] << 8 * (n - 1);
        guessed = guessed || !known->guessed.empty();
    }
    // Otherwise the instruction itself is certain.
    if (!guessed) return std::nullopt;
    const uint16_t addr = static_cast<uint16_t>(to);
    const auto regs = ar.as_const(ar.eval(j.bank));
    if (in_switchable(addr) && !regs) return std::nullopt;
    const Loc t = loc(in_switchable(addr) ? rom->effective_bank(*regs) : uint16_t{0}, addr);
    return plausible(t) ? std::optional(t) : std::nullopt;
}

/// The conditions that say which version of the code in RAM this is, as one.
std::optional<E> Analyzer::given_version(const Conds& conds) {
    std::optional<E> all;
    for (const auto& [c, want] : conds) {
        const auto needs = ar.symbols(c);
        const bool version = want && !needs.empty() && std::all_of(needs.begin(), needs.end(), [&](E s) {
            const Key k = ar.node(s).b;
            const auto starts = [&](uint16_t at, uint16_t op) {
                const auto x = version_ids.lower_bound({at, op});
                return x != version_ids.end() && x->first.first == at;
            };
            const uint16_t at = static_cast<uint16_t>(k);
            return ar.node(s).op != Op::Hw && is_mem(k) && (starts(at, 0) || starts(static_cast<uint16_t>(at - 1), 0xCB00));
        });
        if (version) all = all ? ar.bin(Op::And, *all, c) : c;
    }
    return all;
}

bool Analyzer::resolve_jumps() {
    auto live = live_jumps();
    const Stores all = stores();
    neighbors = words();
    bool changed = false;
    // The ones that take long come last, and only once the others have settled.
    const auto easy = std::stable_partition(live.begin(), live.end(), [&](JumpId id) { return !jumps[id].hard; });
    for (auto next = live.begin(); next != live.end(); ++next) {
        if (out_of_time() || (next == easy && changed)) return true;
        const JumpId id = *next;
        const FuncId func = jumps[id].func;
        const E dest = jumps[id].dest, bank = jumps[id].bank;
        const ScopeId scope = jumps[id].scope;
        const auto fixed = ar.as_const(dest);
        if (fixed && (!in_switchable(*fixed) || ar.as_const(bank))) continue;
        // A small helper that jumps where its caller says is clearer when walked
        // separately for each caller. `push bc; ret` is one, too, if the caller says BC.
        const JumpKind kind = jumps[id].kind;
        const Node pair = ar.node(ar.eval(dest));
        const bool handed = pair.op == Op::Concat && ar.node(pair.a).op == Op::In && is_register_pair(ar.node(pair.a), ar.node(pair.b));
        const bool steered = (kind != JumpKind::Ret || handed) && sc[scope].ctx == 0;
        // The caller of code in RAM often has just put it there, or a part of it.
        const bool in_ram = kind == JumpKind::Vector || kind == JumpKind::Code;
        if (steered && certain.contains(scope) && f[func].kind.tag == Kind::Routine && !f[func].inlined &&
            f[func].owner.size() <= 64) {
            const auto syms = ar.symbols(fixed ? bank : dest);
            const uint16_t at = addr_of(jumps[id].loc);
            const bool asks_caller = std::any_of(syms.begin(), syms.end(), [&](E s) {
                Node n = ar.node(s);
                if (!in_ram) return n.op == Op::In && n.a == func && n.b < NREG;
                if (n.op == Op::Vol) n = ar.node(n.a);
                return n.op == Op::In && n.a == func && is_mem(n.b) && static_cast<uint16_t>(n.b - at) < 3 &&
                       f[func].callers.size() > 1;
            });
            if (asks_caller) {
                set_inline(func, jumps[id].loc);
                changed = true;
                continue;
            }
        }
        auto cached = std::exchange(jumps[id].solved, nullptr);
        const bool same = cached && cached->dest == dest && cached->bank == bank && cached->conds == jumps[id].conds;
        const bool outdated = !same || !still_valid(*cached, all) || (in_ram && cached->at < code_changed_at);
        // What takes long and keeps giving the same answer can wait. Before the
        // analysis ends, nothing is left out.
        const bool rest = same && outdated && jumps[id].hard && !no_rest && passes < jumps[id].rest_until;
        rested = rested || rest;
        if (outdated && !rest) {
            deps = {};
            max_steps = jumps[id].hard ? 300 : MAX_STEPS;
            Solved result;
            if (is_shared_word(dest) && !neighbors.together.contains(ar.node(ar.node(dest).b).b)) {
                // Any two halves would make an address. This is for
                // `follow_pointers`.
                result.truncated = true;
            } else {
                if (in_ram) {
                    const uint16_t at = static_cast<uint16_t>(addr_of(jumps[id].loc) + jumps[id].second);
                    const uint16_t start = versions[version_of(jumps[id].loc)].at;
                    about_code = {start != 0 && start < at ? start : at, static_cast<uint16_t>(at + 2)};
                    const RamByte* known = stored_in(at);
                    numbers_will_do = kind == JumpKind::Code && known && !known->numbers.empty();
                }
                assumption = in_ram ? given_version(jumps[id].conds) : std::nullopt;
                result = solve_target(dest, bank, jumps[id].conds, all, jumps[id].hard, scope);
                assumption.reset();
                about_code.reset();
                numbers_will_do = false;
            }
            keep_stored_together(id, result);
            jumps[id].hard = jumps[id].hard || result.truncated || result.masked;
            cached = std::make_unique<const Jump::Cached>(Jump::Cached{
                dest, bank, jumps[id].conds, std::move(result), std::exchange(deps, {}), walks});
        }
        const bool by_sets = cached->result.truncated && jumps[id].by_sets;
        Found found = find_targets(id, by_sets ? *jumps[id].by_sets : cached->result);
        for (auto& [to, proof] : found.targets) {
            if (only_guessed(jumps[id], to)) proof = Proof::Guess;
        }
        Jump& j = jumps[id];
        j.solved = std::move(cached);
        j.latest.clear();
        j.ruled_out.clear();
        note_search(j, found, by_sets ? *j.by_sets : j.solved->result);
        keep_out(j, found);
        j.problem = std::move(found.problem);
        j.complete = found.all;
        j.only_index = found.only_index;
        const auto same_keys = [](const Targets& a, const Targets& b) {
            return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                              [](const auto& x, const auto& y) { return x.first == y.first; });
        };
        const Targets old = j.targets;
        const bool was_solved = outdated && !rest;
        // Later passes know more table boundaries, so guesses can be withdrawn;
        // stop doing so if that does not converge.
        if (j.kind == JumpKind::Code && is_changing_data(addr_of(j.loc))) {
            std::erase_if(j.targets, [&](const auto& t) { return !found.targets.contains(t.first); });
        } else if (found.complete) {
            j.keep_only(found.targets);
        }
        for (const auto& [to, proof] : found.targets) {
            const Proof mark = j.keeps_changing(to) ? std::max(proof, Jump::UNCONFIRMED) : proof;
            if (mark != Proof::Guess || opt.guess) j.targets.insert_or_assign(to, mark);
            else j.complete = false;
        }
        add_witnessed(j);
        say_withheld(j);
        if (j.kind == JumpKind::Code && !old.empty() && !j.targets.empty()) {
            // It can turn out to be certain and then not any more, but not forever.
            const auto sure = [](const Targets& all) {
                return std::none_of(all.begin(), all.end(), [](const auto& t) { return t.second == Proof::Guess; });
            };
            if (j.revised < Jump::MAX_REVISED && sure(old) != sure(j.targets)) j.revised++;
            if (j.revised >= Jump::MAX_REVISED) {
                for (auto& [_, proof] : j.targets) proof = Proof::Guess;
                if (!opt.guess) j.targets.clear();
                j.complete = false;
                if (!j.problem) j.problem = "it kept changing";
            }
        }
        // Code that is certain is walked in one piece, and code that is not begins a scope.
        const bool fresh = j.kind == JumpKind::Code ? old != j.targets : !same_keys(old, j.targets);
        if (fresh && j.kind == JumpKind::Code) {
            for (const Edge& e : sc[scope].succ) {
                if (e.from == j.loc) rewalk(e.to);
            }
        }
        if (fresh) {
            changed = true;
            rewalk(scope);
        }
        if (j.hard && was_solved) {
            j.idle = fresh ? uint8_t{0} : static_cast<uint8_t>(std::min(j.idle + 1, 5));
            j.rest_until = passes + (size_t{1} << j.idle);
        }
    }
    return changed;
}

}  // namespace gblanes
