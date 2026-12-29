#include "output.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <string_view>
#include <variant>

namespace gblanes {

namespace {

constexpr const char* REGS[NREG] = {"A",  "B",  "C",  "D",  "E",   "H",       "L",         "Zf",
                                    "Nf", "Hf", "Cf", "SP", "IME", "ROMbank", "ROMbankHi", "RAMbank", "RAMon", "BankMode"};
constexpr const char* INTERRUPTS[] = {"VBlank", "LCD", "Timer", "Serial", "Joypad"};
constexpr const char* ELLIPSIS = "\xE2\x80\xA6";

}  // namespace

const char* hardware(uint16_t a) {
    switch (a) {
        case 0xFF00: return "P1";
        case 0xFF01: return "SB";
        case 0xFF02: return "SC";
        case 0xFF04: return "DIV";
        case 0xFF05: return "TIMA";
        case 0xFF06: return "TMA";
        case 0xFF07: return "TAC";
        case 0xFF0F: return "IF";
        case 0xFF10: return "NR10";
        case 0xFF11: return "NR11";
        case 0xFF12: return "NR12";
        case 0xFF13: return "NR13";
        case 0xFF14: return "NR14";
        case 0xFF16: return "NR21";
        case 0xFF17: return "NR22";
        case 0xFF18: return "NR23";
        case 0xFF19: return "NR24";
        case 0xFF1A: return "NR30";
        case 0xFF1B: return "NR31";
        case 0xFF1C: return "NR32";
        case 0xFF1D: return "NR33";
        case 0xFF1E: return "NR34";
        case 0xFF20: return "NR41";
        case 0xFF21: return "NR42";
        case 0xFF22: return "NR43";
        case 0xFF23: return "NR44";
        case 0xFF24: return "NR50";
        case 0xFF25: return "NR51";
        case 0xFF26: return "NR52";
        case 0xFF40: return "LCDC";
        case 0xFF41: return "STAT";
        case 0xFF42: return "SCY";
        case 0xFF43: return "SCX";
        case 0xFF44: return "LY";
        case 0xFF45: return "LYC";
        case 0xFF46: return "DMA";
        case 0xFF47: return "BGP";
        case 0xFF48: return "OBP0";
        case 0xFF49: return "OBP1";
        case 0xFF4A: return "WY";
        case 0xFF4B: return "WX";
        case 0xFF4D: return "KEY1";
        case 0xFF4F: return "VBK";
        case 0xFF51: return "HDMA1";
        case 0xFF52: return "HDMA2";
        case 0xFF53: return "HDMA3";
        case 0xFF54: return "HDMA4";
        case 0xFF55: return "HDMA5";
        case 0xFF56: return "RP";
        case 0xFF68: return "BCPS";
        case 0xFF69: return "BCPD";
        case 0xFF6A: return "OCPS";
        case 0xFF6B: return "OCPD";
        case 0xFF70: return "SVBK";
        case 0xFFFF: return "IE";
        default: return nullptr;
    }
}

namespace {

template <class... Args>
void put(std::string& out, std::format_string<Args...> text, Args&&... args) {
    std::format_to(std::back_inserter(out), text, std::forward<Args>(args)...);
}

std::string quote(std::string_view s) {
    std::string o = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            o += '\\';
            o += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            put(o, "\\u{:04x}", static_cast<unsigned>(c));
        } else {
            o += c;
        }
    }
    o += '"';
    return o;
}

/// What `f` makes of each item, with `separator` in between.
template <class Range, class F>
std::string join(const Range& items, std::string_view separator, F f) {
    std::string o;
    bool first = true;
    for (const auto& x : items) {
        if (!first) o += separator;
        first = false;
        o += f(x);
    }
    return o;
}

template <class Range, class F>
std::string list(const Range& items, F f) {
    return "[" + join(items, ",", f) + "]";
}

std::string number(uint32_t n) { return std::to_string(n); }
std::string quote_text(const std::string& s) { return quote(s); }

/// Results can be larger than memory, so they are written in pieces of this size.
constexpr size_t POURED = size_t{1} << 20;
/// Write out a text once it is longer than `limit`, and go on with an empty one.
void pour(std::string& text, std::ostream& to, size_t limit) {
    if (text.size() <= limit) return;
    to.write(text.data(), static_cast<std::streamsize>(text.size()));
    text.clear();
}
std::string place(Loc l) { return quote(show_loc(l)); }

/// What all copies of a jump say about its targets. The one that is most certain counts, in
/// whatever order they come.
struct Joined {
    Targets targets;
    /// Those that the last searches found in one of the copies, and those of them that searches
    /// before did not find again and again.
    std::set<Loc> up_to_date, steady;
    /// Those that count for more than the last search says, which only guesses them.
    std::set<Loc> only_guessed;
    std::set<uint16_t> assumed_banks;
    std::optional<Loc> cut_at;

    /// Add a target, with the best proof that any copy has for it.
    void add_target(Loc to, Proof proof) {
        // What was seen in play is only less than proven.
        const auto rank = [](Proof p) { return p == Proof::Witnessed ? 1 : p == Proof::Proven ? 0 : 2 + static_cast<int>(p); };
        const auto [at, fresh] = targets.emplace(to, proof);
        if (!fresh && rank(proof) < rank(at->second)) at->second = proof;
    }
    void add(const Jump& j) {
        assumed_banks.insert(j.assumed_banks.begin(), j.assumed_banks.end());
        if (j.cut_at && !j.targets.empty()) cut_at = j.cut_at;
        for (const auto& t : j.targets) {
            add_target(t.first, t.second);
            if (j.is_outdated(t)) continue;
            up_to_date.insert(t.first);
            if (t.second < Proof::Guess && j.latest.at(t.first) == Proof::Guess) only_guessed.insert(t.first);
            if (t.second == Proof::Witnessed || !j.keeps_changing(t.first)) steady.insert(t.first);
        }
    }
    /// A return that leads there without a jump that had to be solved.
    void add(Loc to, Proof proof) {
        add_target(to, proof);
        up_to_date.insert(to);
        steady.insert(to);
    }
    /// Why some targets may be missing or wrong, with what `j` says about it itself.
    std::optional<std::string> problem(const Jump* j) const {
        std::string why = j ? j->problem.value_or("") : "";
        const auto note = [&](size_t n, const std::string& what) {
            if (n > 0) why += std::format("{}{} {}", why.empty() ? "" : "; ", n, what);
        };
        note(targets.size() - up_to_date.size(), "only found by an earlier search");
        note(up_to_date.size() - steady.size(), "found by some searches and not by others");
        note(only_guessed.size(), "only a guess in the last search");
        for (const uint16_t bank : assumed_banks)
            why += std::format("{}assumes that new tasks start in bank ${:02X}", why.empty() ? "" : "; ", bank);
        if (cut_at) {
            why += std::format("{}no way back from the call at {} was followed, so values can be missing", why.empty() ? "" : "; ",
                               show_loc(*cut_at));
        }
        return why.empty() ? std::nullopt : std::optional(std::move(why));
    }
};

/// The first items of a range, at most `max`.
template <class Range>
auto first_few(const Range& items, size_t max) {
    std::vector<typename Range::value_type> out;
    for (const auto& x : items) {
        if (out.size() == max) break;
        out.push_back(x);
    }
    return out;
}

/// Both sides of the first `separator`, if there is exactly one.
std::optional<std::pair<std::string, std::string>> split_only(const std::string& text, std::string_view separator) {
    std::optional<size_t> at;
    int depth = 0;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '(' || text[i] == '[') depth++;
        if (text[i] == ')' || text[i] == ']') depth--;
        // Inside brackets it is part of something else.
        if (depth != 0 || text.compare(i, separator.size(), separator) != 0) continue;
        if (at) return std::nullopt;
        at = i;
    }
    if (!at) return std::nullopt;
    return std::pair(text.substr(0, *at), text.substr(*at + separator.size()));
}

/// Whether a word is what `push` saves: a pair of registers as they were when the routine was
/// entered, or one with the flags.
bool is_saved(const Arena& ar, E word) {
    const Node n = ar.node(word);
    if (n.op != Op::Concat) return false;
    const Node hi = ar.node(n.a), lo = ar.node(n.b);
    return lo.op == Op::PackF || (hi.op == Op::In && lo.op == Op::In && hi.b < NREG && lo.b == hi.b + 1);
}

/// Cut a text off after 120 characters.
void shorten(std::string& text) {
    size_t chars = 0, cut = 0;
    for (size_t i = 0; i < text.size(); i++) {
        if ((text[i] & 0xC0) == 0x80) continue;  // inside a character
        if (chars == 119) cut = i;
        chars++;
    }
    if (chars > 120) {
        text.resize(cut);
        text += ELLIPSIS;
    }
}

/// The register pair an instruction writes: 0 BC, 1 DE, 2 HL.
std::optional<int> pair_written(const Instr& i) {
    if (i.cb) return std::nullopt;
    switch (i.op) {
        case 0x22: case 0x32: case 0x2A: case 0x3A: case 0x09: case 0x19: case 0x29: case 0x39: case 0xF8:
            return 2;
        case 0xC1: case 0xD1: case 0xE1: case 0x01: case 0x11: case 0x21: case 0x03: case 0x13: case 0x23:
        case 0x0B: case 0x1B: case 0x2B:
            return i.op >> 4 & 3;
        default: return std::nullopt;
    }
}

}  // namespace

std::optional<int> pair_used(const Instr& i) {
    const int z = i.op & 7, y = i.op >> 3 & 7;
    if (i.cb) return z == 6 ? std::optional(2) : std::nullopt;
    switch (i.op) {
        case 0x02: case 0x0A: return 0;
        case 0x12: case 0x1A: return 1;
        case 0x22: case 0x2A: case 0x32: case 0x3A: case 0x34: case 0x35: case 0x36: return 2;
        default: break;
    }
    const bool uses_hl = i.op != 0x76 && i.op >= 0x40 && i.op < 0xC0 && (z == 6 || (i.op < 0x80 && y == 6));
    return uses_hl ? std::optional(2) : std::nullopt;
}

namespace {

/// `ldh [c], a` and `ldh a, [c]`.
bool uses_c(const Instr& i) { return !i.cb && (i.op == 0xE2 || i.op == 0xF2); }

bool between(Key k, Key first, Key last) { return k >= first && k <= last; }

}  // namespace

// ----- Names ----------------------------------------------------------------

std::string Analyzer::key_name(Key k) const {
    if (k < NREG) return REGS[k];
    if (k == KEY_RET) return "return address";
    if (k >= KEY_PAIR && k < KEY_PAIR + 3) {
        static constexpr const char* PAIRS[] = {"BC", "DE", "HL"};
        return PAIRS[k - KEY_PAIR];
    }
    if (is_sym(k)) return "[" + show(k & ~SYM) + "]";
    const uint8_t bank = static_cast<uint8_t>(k >> 16);
    const uint16_t addr = static_cast<uint16_t>(k);
    std::string s = "[";
    if (const char* name = hardware(addr)) {
        s += name;
    } else {
        if (bank == 0xFF) {
            s += "?:";
        } else if (bank != 0) {
            append_hex(s, bank, 1);
            s += ':';
        }
        append_value(s, addr, 4);
    }
    s += ']';
    return s;
}

std::string Analyzer::symbol_name(const Node& n, const std::string& key, FuncId within) const {
    switch (n.op) {
        case Op::In:
            if (n.a == within) return key + "_in";
            return key + "_in@" + show_loc(f[n.a].entry);
        case Op::Phi: {
            const Scope& s = sc[n.a];
            std::string text = key + "@";
            text += s.loc == EXIT ? "end of " + show_loc(f[s.func].entry) : show_loc(s.loc);
            if (s.ctx != 0) text += "'" + std::to_string(s.ctx);
            return text;
        }
        case Op::Out: {
            const Site& s = sites[n.a];
            return key + "_after@" + show_loc(s.loc) + (s.step > 0 ? "#" + std::to_string(s.step + 1) : "");
        }
        case Op::Vol:
            if (n.b < NREG && left_by_open_call(n)) return key + "_after@" + ar.show_when(n.c);
            if (n.b < NREG && switches_at(ar.at_of(n.c)).empty()) return key + "_irq@" + ar.show_when(n.c);
            return key + (ar.at_of(n.c) == SOMEWHERE ? "_now" : "_now@" + ar.show_when(n.c));
        case Op::Long: return key + "_long@" + show_loc(n.a);
        case Op::Init: return key + "_powerup";
        default: return "unknown@" + show_loc(n.a);
    }
}

std::string Analyzer::show(E root, FuncId within) const {
    std::string text = ar.show(root, [this, within](E, const Node& n) -> std::string {
        if (n.op == Op::Hw) {
            const uint16_t at = static_cast<uint16_t>(n.a);
            return key_name(mem_key(0, at)) + (rom->keeps_half(at) ? "_open@" : "@") + ar.show_when(n.b);
        }
        return symbol_name(n, n.op == Op::Init ? key_name(n.a) : key_name(n.b), within);
    });
    if (ar.as_const(root)) return text;
    if (const auto v = ar.number(root)) {
        text += " (= ";
        append_value(text, *v, ar.bits(root) > 8 ? 4 : 2);
        text += ')';
    }
    return text;
}

/// The end of the name of a place in RAM. If other code can be there, too, that has the number of
/// the version in it.
std::string Analyzer::ram_name(Loc l) const {
    std::string name = std::format("RAM_{:04X}", addr_of(l));
    if (version_of(l) != 0) put(name, "_v{}", versions[version_of(l)].name);
    return name;
}

std::string Analyzer::routine_name(FuncId id) const {
    const Func& func = f[id];
    if (func.kind.tag == Kind::Main) return "Main";
    if (func.kind.tag == Kind::Interrupt) return std::string(INTERRUPTS[func.kind.n]) + "Interrupt";
    const Loc l = func.entry;
    if (addr_of(l) >= 0x8000) return "Sub_" + ram_name(l);
    return std::format("Sub_{:02X}_{:04X}", bank_of(l), addr_of(l));
}

// ----- Collecting -----------------------------------------------------------

/// Walk a scope once more to see what each instruction does.
std::vector<Report::Effects> Report::replay(Analyzer& a, ScopeId s) {
    const Scope& sc = a.sc[s];
    State st = a.start_of(s);
    std::vector<Effects> out;
    for (size_t n = 0; n < sc.instrs.size(); n++) {
        const Instr& i = sc.instrs[n];
        const Flow flow = i.flow();
        const auto here = [n](const auto& x) { return x.first == n; };
        Effects fx;
        if (flow.conditional()) fx.cond = st.condition(a.ar, flow.cond);
        if (const auto pair = pair_used(i)) {
            fx.used = a.ar.number(st.pair(a.ar, *pair));
            if (!fx.used) fx.address = a.ar.eval(st.pair(a.ar, *pair));
        } else if (uses_c(i)) {
            if (const auto c = a.ar.number(st.r[reg::C])) fx.used = static_cast<uint16_t>(0xFF00 | *c);
        }
        if (flow.kind == Flow::Next) {
            const State before = st;
            Log log;
            Env env = a.env(sc.func, s, i.loc, log);
            const auto operand = std::find_if(sc.computed.begin(), sc.computed.end(), here);
            if (operand != sc.computed.end()) env.operand = operand->second;
            if (!i.cb && i.op == 0x76) fx.waits_for = st.arriving(env);
            st.exec(env, i);
            if (is_banked(i.loc) && !st.bank(a.ar)) st.set_bank(a.ar, bank_of(i.loc));
            // Using a register as an address replaces its tree by the value, which
            // is not a write.
            for (Key r = 0; r < NREG; r++) {
                if (st.r[r] != before.r[r] && st.r[r] != a.ar.eval(before.r[r])) fx.writes.push_back({r, st.r[r]});
            }
            if (!i.is_push()) {
                for (const auto& [k, v] : log.writes) fx.writes.push_back({k, v});
                st.mem.diff(before.mem, [&](Key k, int size, PMap::Maybe fresh, auto) {
                    if (!is_sym(k) || !fresh) return;
                    for (Key n = 0; n < Key{1} << size; n++) fx.writes.push_back({k + n, tree_of(a.ar, k + n, *fresh)});
                });
            }
            fx.shown = fx.writes;
            if (const auto p = pair_written(i)) {
                const Key high = reg::B + 2 * static_cast<Key>(*p);
                std::erase_if(fx.shown, [&](const Stored& x) { return x.key == high || x.key == high + 1; });
                const E v = st.pair(a.ar, *p);
                fx.shown.insert(fx.shown.begin(), {KEY_PAIR + static_cast<Key>(*p), v});
            }
        } else {
            const auto after = std::find_if(sc.after_call.begin(), sc.after_call.end(), here);
            if (after != sc.after_call.end()) st = after->second;
        }
        out.push_back(std::move(fx));
    }
    return out;
}

/// The alternatives a symbol stands for.
std::vector<E> Report::definitions(Analyzer& a, E sym) {
    const Node n = a.ar.node(sym);
    std::vector<std::pair<FuncId, State>> from;
    std::vector<E> out;
    switch (n.op) {
        case Op::Phi: {
            const Scope& s = a.sc[n.a];
            for (const Edge* e : a.arrivals(n.a)) from.emplace_back(s.func, e->state);
            if (a.at_entry(s) && !is_sym(n.b)) from.emplace_back(s.func, a.f[s.func].init);
            break;
        }
        case Op::In:
            if (n.b == KEY_RET) break;
            for (const SiteId s : a.f[n.a].callers) out.push_back(a.handed_over(a.sites[s], n.b));
            break;
        case Op::Out:
            for (const FuncId g : a.sites[n.a].callees) {
                if (auto st = a.outcome(n.a, g)) from.emplace_back(a.sites[n.a].func, std::move(*st));
            }
            break;
        case Op::Long: out.push_back(n.c); break;
        case Op::Vol:
            out.push_back(n.a);
            for (const E v : a.also_stored(n.b, n.c)) out.push_back(v);
            break;
        default: break;
    }
    for (const auto& [id, st] : from) out.push_back(st.get(a.ar, a.origin(id), a.opt.cgb, a.leads, n.b));
    sort_unique(out);
    std::erase(out, sym);
    return out;
}

Report::Report(Analyzer& analyzer) : a(analyzer), live(analyzer.live_scopes()), inputs(analyzer.f.size()) {
    std::vector<E> todo;
    for (const ScopeId s : live) {
        first_effect.insert(s, effects.size());
        size_t at = 0;
        for (const Effects& fx : replay(analyzer, s)) {
            trust(a.sc[s].instrs[at++].loc, fx.waits_for);
            const auto c = fx.cond.value_or(std::pair<E, bool>());
            effects.push_back({stored.size(), static_cast<uint32_t>(fx.writes.size()),
                               static_cast<uint32_t>(fx.shown.size()), c.first, fx.cond.has_value(), c.second});
            for (const Written* list : {&fx.writes, &fx.shown}) {
                for (const Stored& x : *list) stored.push_back(x);
            }
            for (const auto& [k, e] : fx.writes) {
                if (!between(k, reg::FZ, reg::SP)) todo.push_back(e);
            }
        }
        const Scope& sc = a.sc[s];
        for (const Edge& e : sc.succ) {
            for (const auto& c : e.conds) todo.push_back(c.first);
        }
        for (const JumpId id : sc.jumps) {
            todo.push_back(a.jumps[id].dest);
            todo.push_back(a.jumps[id].bank);
            (a.jumps[id].kind == JumpKind::Code ? uncertain : jumps).push_back(id);
        }
    }
    sort_unique(todo);
    // Registers are followed all the way back. For cells that would lead to most of
    // memory in most of the program; where those come from is listed by scope and by
    // routine.
    const size_t used = todo.size();
    for (size_t at = 0; at < todo.size(); at++) {
        for (const E s : a.ar.symbols(todo[at])) {
            const Key k = a.ar.node(s).b;
            if (symbols.contains(s) || (at >= used && is_mem(k))) continue;
            if (is_mem(k) && !is_sym(k) && k != KEY_RET) read.insert(k, {1, 0});
            const std::vector<E> vals = definitions(analyzer, s);
            todo.insert(todo.end(), vals.begin(), vals.end());
            symbols.insert(s, {alternatives.size(), static_cast<uint32_t>(vals.size())});
            for (const E v : vals) alternatives.push_back(v);
            symbol_order.push_back(s);
        }
    }
    std::sort(symbol_order.begin(), symbol_order.end());
    for (const E e : symbol_order) {
        const Node n = a.ar.node(e);
        if (n.op == Op::In) inputs[n.a].push_back(e);
        if (n.op == Op::Phi) merged[n.a].push_back(e);
    }
    for (auto& [_, list] : merged) {
        std::sort(list.begin(), list.end(), [&](E x, E y) { return a.ar.node(x).b < a.ar.node(y).b; });
    }
    for (const ScopeId s : live) {
        const Scope& sc = a.sc[s];
        const auto add = [&](Loc l, E addr, bool writes) {
            Lead& lead = leads[l];
            lead.addresses.insert(a.show(addr));
            (writes ? lead.writes : lead.reads) = true;
            const Pointer* p = a.pointers.get({s, addr});
            if (!p || p->reach.empty() || p->reach.size() == 0x10000) {
                lead.unknown = true;
            } else {
                lead.reach.merge(p->reach);
            }
        };
        for (const auto& [l, addr] : sc.wild) add(l, addr, true);
        for (const auto& [l, addr] : sc.wild_reads) add(l, addr, false);
        for (const Settled& x : sc.settled) add(x.at, x.addr, x.writes);
    }
    // Code that several routines share can use a plain number in one of them.
    for (const ScopeId s : live) {
        const Scope& sc = a.sc[s];
        const auto listed = [&](Loc l) {
            const auto here = [l](const auto& x) { return x.first == l; };
            return std::any_of(sc.wild.begin(), sc.wild.end(), here) ||
                   std::any_of(sc.wild_reads.begin(), sc.wild_reads.end(), here) ||
                   std::any_of(sc.settled.begin(), sc.settled.end(), [l](const Settled& x) { return x.at == l; });
        };
        const auto shared = [&](const Instr& i) {
            return (pair_used(i) || uses_c(i)) && leads.contains(i.loc) && !listed(i.loc);
        };
        if (std::none_of(sc.instrs.begin(), sc.instrs.end(), shared)) continue;
        const auto all = replay(analyzer, s);
        for (size_t n = 0; n < sc.instrs.size(); n++) {
            if (!shared(sc.instrs[n])) continue;
            Lead& lead = leads[sc.instrs[n].loc];
            if (!all[n].used) {
                // What is there was known, so nobody had to ask for the address.
                const auto at = all[n].address;
                const Pointer* p = at ? a.pointers.get({s, *at}) : nullptr;
                if (at) lead.addresses.insert(a.show(*at));
                if (!p || p->reach.empty() || p->reach.size() == 0x10000) {
                    lead.unknown = true;
                } else {
                    lead.reach.merge(p->reach);
                }
                continue;
            }
            lead.addresses.insert(std::format("${:04X}", *all[n].used));
            lead.reach.merge(Ranges(*all[n].used));
        }
    }
    std::sort(jumps.begin(), jumps.end(), [&](JumpId x, JumpId y) {
        return std::pair(a.jumps[x].loc, x) < std::pair(a.jumps[y].loc, y);
    });
    for (FuncId id = 0; id < a.f.size(); id++) {
        if (a.f[id].retired) continue;
        for (auto& [header, body] : a.find_loops(id)) {
            const Loop* lp = a.sc[header].loop.get();
            std::optional<uint32_t> iterations;
            if (lp && lp->body == body && lp->fixed) iterations = lp->fixed->iterations;
            loops.push_back({id, header, body, iterations});
        }
    }
    // Copies on ways that contradict themselves only count where there are no others.
    FxSet<Loc> possible;
    for (const bool dead : {false, true}) {
        for (const ScopeId s : live) {
            const auto& instrs = a.sc[s].instrs;
            if (a.sc[s].dead != dead || a.never_run.contains(s)) continue;
            for (uint32_t n = 0; n < instrs.size(); n++) {
                if (!dead) possible.insert(instrs[n].loc);
                if (!dead || !possible.contains(instrs[n].loc)) places.emplace_back(instrs[n].loc, s, n);
            }
        }
    }
    std::sort(places.begin(), places.end());
    find_assumptions();
    find_globals();
    find_addresses();
    find_stack_stores();
    find_waits(analyzer);
    find_guessed_stores();
    find_unused_results(analyzer);
}

/// Has to come last: the order in which trees are built shows in the listing.
void Report::find_unused_results(Analyzer& analyzer) {
    const auto count = [&] {
        std::array<size_t, 3> n{};
        for (FuncId id = 0; id < a.f.size(); id++) {
            if (a.f[id].retired) continue;
            for (const auto& [k, _] : results(id)) {
                if (k <= reg::FC) n[k < reg::FZ ? 0 : 1]++;
            }
            // Everything that is stored elsewhere has an effect, so it would only hide how many there are.
            known_cells(id).each([&](Key k, int size, Content) {
                for (Key x = k; x < k + (Key{1} << size); x++) {
                    const uint16_t at = static_cast<uint16_t>(x);
                    n[2] += is_mem(x) && ((at >= 0xC000 && at < 0xE000) || (at >= 0xFF80 && at != 0xFFFF));
                }
            });
        }
        return n;
    };
    all_results = count();
    liveness.emplace(analyzer);
    used_results = count();
}

void Report::trust(Loc at, uint8_t handlers) {
    uint32_t registers = 0;
    for (size_t n = 0; n < a.maybe_lost.size(); n++) {
        if ((handlers >> n & 1) != 0) registers |= a.maybe_lost[n];
    }
    for (size_t n = 0; n < a.maybe_lost.size(); n++) {
        if ((handlers >> n & 1) != 0) registers &= ~a.handlers.registers[n];
    }
    if (registers != 0) trusts[at] |= registers;
}

/// Loops that wait for a handler to change a cell, as in `Analyzer::walk`.
void Report::find_waits(Analyzer& analyzer) {
    for (const ScopeId s : live) {
        const Scope& sc = a.sc[s];
        if (sc.instrs.empty() || sc.instrs.size() > 8 || !sc.writes.empty() || !sc.wild.empty()) continue;
        uint8_t who = 0;
        for (const Key k : sc.reads) who |= a.handlers.write(a.leads.banks, k);
        for (const Edge& e : sc.succ) {
            if (who == 0 || e.to != s) continue;
            Log log;
            Env env = analyzer.env(sc.func, s, sc.instrs.back().loc, log);
            trust(sc.instrs.back().loc, who & e.state.arriving(env));
        }
    }
}

std::string Report::cond(std::pair<E, bool> c, FuncId within) const {
    if (const auto k = a.ar.as_const(c.first)) return (*k == 1) == c.second ? "always" : "never";
    // Show "x is false" as the negated comparison.
    std::string text = a.show(c.first, within);
    if (c.second) return text;
    const Op op = a.ar.node(c.first).op;
    if (op == Op::IsZero) {
        if (const auto sides = split_only(text, " == ")) return sides->first + " != " + sides->second;
    } else if (op == Op::Borrow) {
        if (const auto sides = split_only(text, " < ")) return sides->first + " >= " + sides->second;
    }
    return "!(" + text + ")";
}

/// The first jump whose targets are not all known, in the routines that are called at the
/// end of `s` or in those they call and do not come back from, or the first place in RAM where
/// something else can be. It could lead back.
std::optional<Report::WayOut> Report::way_out(ScopeId s) const {
    std::optional<WayOut> first;
    const auto add = [&](Loc at, bool code) {
        if (!first || at < first->at) first = WayOut{at, code};
    };
    std::set<FuncId> seen;
    std::vector<ScopeId> todo{s};
    while (!todo.empty()) {
        const Scope& from = a.sc[todo.back()];
        todo.pop_back();
        for (const SiteId x : from.sites) {
            for (const FuncId g : a.sites[x].callees) {
                if (a.f[g].summary || !seen.insert(g).second) continue;
                for (const ScopeId inner : a.f[g].scopes) {
                    if (!first_effect.contains(inner)) continue;
                    todo.push_back(inner);
                    const Scope& other = a.sc[inner];
                    const auto& code = other.instrs;
                    if (other.end.tag == End::NoCode) add(code.empty() ? other.loc : beside(other.loc, code.back().next_addr()), true);
                    for (const JumpId j : other.jumps) {
                        if (a.jumps[j].complete || a.ar.as_const(a.jumps[j].dest)) continue;
                        add(a.jumps[j].loc, a.jumps[j].kind == JumpKind::Code);
                    }
                }
            }
        }
    }
    return first;
}

std::optional<std::string> Report::end_text(ScopeId s) const {
    const End end = a.sc[s].end;
    switch (end.tag) {
        case End::Edges:
            if (const auto& x = a.sc[s].returns; x && !a.all_returns_known(*x, a.sc[s].func)) {
                return "not all places that it returns to are known";
            }
            if (end.partly) {
                return "on other paths it returns to something not known as a return address: either they are never taken, or code is missing there";
            }
            return std::nullopt;
        case End::NeverReturns:
            if (const auto out = way_out(s)) {
                return "no way back from the routine called here was found; " +
                       std::string(out->code ? "it is not certain what is in RAM at " : "not all targets are known at ") +
                       show_loc(out->at);
            }
            // Or it ends where nobody knows how it goes on: see `Analyzer::open_end`.
            for (const SiteId x : a.sc[s].sites) {
                for (const FuncId g : a.sites[x].callees) {
                    const auto open = a.open_ends.find(g);
                    if (open == a.open_ends.end()) continue;
                    return "no way back from the routine called here was found, but one may be missing: see " + show_loc(open->second);
                }
            }
            return "the routine called here never returns";
        case End::Illegal:
            if (const auto& code = a.sc[s].instrs; !code.empty() && a.in_filler(code.back().loc)) {
                return a.nothing_at_38 ? "there is no routine at $38: probably not code" : "unused space from here on: probably not code";
            }
            return "illegal opcode: probably not code";
        case End::NoCode:
            for (const JumpId id : a.sc[s].jumps) {
                const Jump& j = a.jumps[id];
                if (j.kind == JumpKind::Code && j.targets.empty() && j.problem)
                    return "code in RAM that is not known: " + *j.problem;
            }
            return "code in RAM that was never seen being written";
        case End::Restart: return "leaves its callers behind and starts over at " + show_loc(end.to);
        case End::Unresolved: return "destination unknown";
        case End::Unbalanced: {
            std::string value = a.show(end.value, a.sc[s].func);
            shorten(value);
            if (is_saved(a.ar, end.value)) {
                return "returns to " + value + ", which looks like a saved register: taken for a path that never runs";
            }
            return "returns to " + value + ", not known as a return address: either never taken, or code is missing there";
        }
        case End::GaveUp: return "did not settle; results here are incomplete";
    }
    return std::nullopt;
}

/// Why each lane stopped, from where its last scope leads.
std::vector<std::string> Report::lane_ends() const {
    std::vector<std::string> ends(a.lanes.size());
    FxMap<ScopeId, const FlatSet<ScopeId>*> headers;
    for (const LoopInfo& l : loops) headers.insert(l.header, &l.body);
    for (const ScopeId s : live) {
        const Scope& sc = a.sc[s];
        std::string& out = ends[sc.lane];
        const auto note = [&](const std::string& text) {
            if (out.find(text) != std::string::npos) return;
            if (!out.empty()) out += "; ";
            out += text;
        };
        if (const auto text = end_text(s)) note(*text);
        for (const Edge& e : sc.succ) {
            const Scope& to = a.sc[e.to];
            const auto* body = headers.get(e.to);
            if (to.loc == EXIT) {
                note("returned");
            } else if (body && (*body)->contains(s)) {
                note("looped to " + show_loc(to.loc));
            } else if (to.lane != sc.lane && e.kind != EdgeKind::Taken && e.kind != EdgeKind::Indirect) {
                note(std::format("joined lane {} at {}", to.lane, show_loc(to.loc)));
            }
        }
    }
    return ends;
}

/// Bytes decoded as instructions, by location. Where several scopes contain an
/// instruction, the most ordinary one stands for it, but none that is only a guess as long
/// as another one is not.
Report::Code Report::code() const {
    std::vector<ScopeId> order = live;
    const auto rank = [&](ScopeId s) {
        const Scope& sc = a.sc[s];
        return std::tuple(a.never_run.contains(s), sc.dead, !a.certain.contains(s), sc.ctx != 0, sc.func, s);
    };
    std::sort(order.begin(), order.end(), [&](ScopeId x, ScopeId y) { return rank(x) < rank(y); });
    Code code;
    for (const ScopeId s : order) {
        const auto& instrs = a.sc[s].instrs;
        for (size_t n = 0; n < instrs.size(); n++) code.emplace(instrs[n].loc, std::pair(s, n));
    }
    return code;
}

std::string Report::values(E e, FuncId within, size_t max) const {
    const auto vals = definitions_of(e);
    if (vals.empty()) return "unknown";
    std::string out = join(first_few(vals, max), " | ", [&](E v) { return a.show(v, within); });
    if (vals.size() > max) put(out, " | {} more", vals.size() - max);
    return out;
}

// ----- Disassembly ----------------------------------------------------------

/// The text of an instruction whose operand is filled in at run time.
static std::string patched_text(const Instr& i) {
    std::string text = i.text([](uint16_t) { return "<computed>"; });
    const size_t from = i.flow().kind == Flow::Next ? text.rfind('$') : std::string::npos;
    if (from == std::string::npos) return text;
    const size_t to = std::min(text.find_first_not_of("0123456789ABCDEF", from + 1), text.size());
    const bool high = i.op == 0xE0 || i.op == 0xF0;
    return text.substr(0, from) + (high ? "$FF00 + " : "") + "<computed>" + text.substr(to);
}

void Report::disassembly(std::ostream& to) const {
    const Code code = this->code();
    std::string out;
    put(out, "; {} - annotated by gblanes\n", a.rom->title);
    out +=
        "; X_in: value on entry to the routine.  X@loc: symbol where paths merge.\n"
        "; Jump targets: 01:4000 proven, 01:4000~ likely (every table slot is code), 01:4000? a guess, 01:4000! seen "
        "in play. A note says how many were only found by an earlier search.\n"
        "; X_after@loc: result of the call there.  X_now@loc: an interrupt or a pointer may have changed it.\n"
        "; g_C0A0: a global, a cell that some instruction stores to at an address that is always the same.  rLCDC: a hardware\n"
        "; register. Both are defined below. Cells that are only read, or only reached through changing addresses, keep theirs.\n"
        "; Values assume that a store \"at anywhere\", \"at about ...\" or at more than 8192 addresses does not hit a\n"
        "; cell with a known value, and that one which goes on from work RAM into its copy at $E000 does not get that far.\n"
        "; Reads that depend on that say \"if loc did not change it\". The lists of jump targets and of the interrupts that can be\n"
        "; enabled assume it, too, and do not say so. A store that could be anywhere from $FF00 to $FFFF is taken not to\n"
        "; enable an interrupt.\n"
        "; They also assume that what was stored through a pointer that could be anywhere, or in ROM as well as in RAM, is read\n"
        "; back unchanged, and that a stack is in RAM if the stack pointer is not known.\n"
        "; [X]@loc#2: another reading (or call) by the instruction at loc.  X@loc'2: in one copy of a routine walked inside its\n"
        "; callers.  X_irq@loc: an interrupt handler that does not restore X may have run there.\n"
        "; Of code with several copies the first is shown; \"other copies differ\" marks what does not hold in all.\n"
        "; \"returns\" leaves out what has no effect after the routine returns, wherever that is: as far as the code was found,\n"
        "; nothing reads it, or only to work out what has no effect either. How long something takes does not count. It is taken for\n"
        "; granted that code that was not found, and reads through pointers that can lead elsewhere as well, do not look at what other\n"
        "; routines have saved on a stack, and that a stack does not grow into cells that the program uses for something else.\n";
    if (a.rom->ram_banks > 0) {
        out += "; Values assume that RAM of the cartridge is switched on when a pointer or the stack is there.\n";
    }
    if (a.rom->mbc == Mbc::Mbc2) {
        out += "; RAM of the cartridge has 512 cells, which repeat all the way to $BFFF: [$A000] is the cell at $A200, too. They only\n"
               "; keep the lower 4 bits of what is stored. X_open@loc: what was read there in the upper 4 bits, which can be anything.\n";
    }
    std::set<uint16_t> named;
    const std::string about = with_names(summary(), named);
    for (size_t at = 0; at < about.size();) {
        const size_t end = about.find('\n', at);
        put(out, "; {}\n", std::string_view(about).substr(at, end - at));
        at = end + 1;
    }
    // The names that the code needs are only known after it, but come first.
    std::string top = std::move(out);
    out.clear();
    DiskArray<char> body;
    const auto keep = [&](size_t limit) {
        if (out.size() <= limit) return;
        const std::string text = with_names(out, named);
        const size_t from = body.size();
        body.resize(from + text.size());
        std::copy(text.begin(), text.end(), body.data() + from);
        out.clear();
    };
    FxSet<Loc> starts;
    for (const ScopeId s : live) starts.insert(a.sc[s].loc);
    FxMap<Loc, FuncId> routines;
    for (FuncId id = static_cast<FuncId>(a.f.size()); id-- > 0;) {
        if (!a.f[id].retired || starts.contains(a.f[id].entry)) routines.insert(a.f[id].entry, id);
    }
    const auto label = [&](Loc l) {
        if (const FuncId* id = routines.get(l)) return a.routine_name(*id);
        if (addr_of(l) >= 0x8000) return "L_" + a.ram_name(l);
        return std::format("L_{:02X}_{:04X}", bank_of(l), addr_of(l));
    };
    constexpr uint32_t RAM = 0x1'0000;
    // Code in RAM comes after the first bank, one version after the other.
    std::vector<std::pair<Loc, std::pair<ScopeId, size_t>>> order(code.begin(), code.end());
    std::stable_sort(order.begin(), order.end(), [](const auto& x, const auto& y) {
        const auto place = [](Loc l) { return std::pair(addr_of(l) >= 0x8000 ? 0 : bank_of(l), addr_of(l) >= 0x8000); };
        return place(x.first) < place(y.first);
    });
    const std::string rule(70, '#');
    Loc at = 0;
    uint32_t region = UINT32_MAX;
    ScopeId prev = NOBODY;
    for (const auto& [l, where] : order) {
        keep(POURED);
        const auto [s, n] = where;
        const Scope& sc = a.sc[s];
        const Instr& i = sc.instrs[n];
        const uint32_t r = addr_of(l) >= 0x8000 ? RAM + a.versions[version_of(l)].name : bank_of(l) + (is_banked(l) ? 0x2'0000 : 0);
        if (r != region) {
            gap(out, at, std::nullopt);
            std::string name = addr_of(l) >= 0x8000 ? "Code in RAM" : std::format("ROM bank ${:02X}", bank_of(l));
            if (const auto& v = a.versions[version_of(l)]; v.at != 0)
                put(name, ", version {}: when ${:02X} is at ${:04X}", v.name, v.last(), v.last_at());
            put(out, "\n; {0}\n; {1}\n; {0}\n", rule, name);
            region = r;
            at = addr_of(l) >= 0x8000 ? l : loc(bank_of(l), is_banked(l) ? 0x4000 : 0);
        }
        if (l > at) gap(out, at, l);
        if (l < at) out += "; overlaps the instruction above\n";
        if (starts.contains(l) || s != prev) {
            const FuncId* routine = routines.get(l);
            scope_header(out, s, l, routine ? std::optional(*routine) : std::nullopt, label(l), n == 0);
        }
        prev = s;
        at = std::max(at, l + i.len);
        const auto target = [&, &sc = sc, l = l](uint16_t t) {
            const auto known = [&]() -> std::optional<Loc> {
                const auto fits = [t](Loc x) { return x != EXIT && addr_of(x) == t; };
                for (const Edge& e : sc.succ) {
                    if (fits(a.sc[e.to].loc)) return a.sc[e.to].loc;
                }
                for (const SiteId x : sc.sites) {
                    for (const FuncId g : a.sites[x].callees) {
                        if (fits(a.f[g].entry)) return a.f[g].entry;
                    }
                }
                return std::nullopt;
            }();
            const Loc to = known.value_or(loc(is_banked(l) ? bank_of(l) : static_cast<uint16_t>(a.rom->banks - 1), t));
            return known || code.contains(to) ? label(to) : std::format("${:04X}", t);
        };
        const bool computed =
            std::any_of(sc.computed.begin(), sc.computed.end(), [n = n](const auto& x) { return x.first == n; });
        const std::string text = computed ? patched_text(i) : with_names(i.text(target), i, named);
        put(out, "    {:<26} ; {}", text, show_loc(l));
        if (const std::string note = instr_note(s, n); !note.empty()) out += "  " + note;
        out += '\n';
        // Nothing is listed where it is not known what is there.
        const auto unknown = [&](ScopeId to) {
            const Scope& next = a.sc[to];
            if (!next.instrs.empty() || addr_of(next.loc) < 0x8000 || next.loc == EXIT) return;
            if (const auto end = end_text(to)) put(out, "    ; lane ends at {}: {}\n", show_loc(next.loc), *end);
        };
        for (const SiteId x : sc.sites) {
            if (a.sites[x].loc != i.loc) continue;
            for (const FuncId g : a.sites[x].callees) unknown(a.f[g].first());
        }
        if (n + 1 == sc.instrs.size()) {
            // After a `ret` with a condition the scope goes on.
            const bool goes_on = std::any_of(sc.succ.begin(), sc.succ.end(), [](const Edge& e) { return e.kind == EdgeKind::Fall; });
            if (const auto end = end_text(s)) put(out, "    ; {}: {}\n", goes_on ? "if it returns" : "lane ends", *end);
            for (const Edge& e : sc.succ) {
                if (!e.dead) unknown(e.to);
            }
        }
    }
    gap(out, at, std::nullopt);
    keep(0);
    top += definitions_of_names(named);
    to.write(top.data(), static_cast<std::streamsize>(top.size()));
    to.write(body.data(), static_cast<std::streamsize>(body.size()));
}

/// Mention bytes between two locations that no lane reached. Without `to`, up to
/// the end of the bank.
void Report::gap(std::string& out, Loc from, std::optional<Loc> to) const {
    const uint32_t start = addr_of(from);
    if (!to && (start == 0 || start > 0x8000)) return;
    const uint32_t end = to ? addr_of(*to) : bank_of(from) == 0 && start <= 0x4000 ? 0x4000 : 0x8000;
    if (end > start && start < 0x8000) {
        put(out, "\n; {} - ${:04X} not reached ({} bytes)\n", show_loc(from), end - 1, end - start);
    }
}

void Report::scope_header(std::string& out, ScopeId s, Loc l, std::optional<FuncId> routine, const std::string& label,
                          bool first) const {
    const Scope& sc = a.sc[s];
    out += '\n';
    if (routine) {
        const Func& func = a.f[*routine];
        // As a literal: MSVC 14.50 gets `std::string(70, '=')` wrong when it optimizes
        // the whole program. The last four characters become zero.
        out += "; ======================================================================\n";
        std::set<Loc> from;
        for (const SiteId x : func.callers) from.insert(a.sites[x].loc);
        if (!from.empty()) {
            put(out, "; called from {}", join(first_few(from, 10), " ", show_loc));
            if (from.size() > 10) put(out, " and {} more", from.size() - 10);
            out += '\n';
        }
        if (func.inline_why) {
            put(out, "; depends on its caller at {} (return address or jump target): walked inside each caller\n",
                show_loc(*func.inline_why));
        }
        if (const auto open = a.open_ends.find(*routine); open != a.open_ends.end()) {
            put(out, "; can also return in a way that was not found: see {}\n", show_loc(open->second));
        }
        int shown = 0;
        if (func.kind.tag == Kind::Routine) {
            for (const E e : inputs[*routine]) {
                const Key k = a.ar.node(e).b;
                if (between(k, reg::SP, reg::BANK_MODE)) continue;
                if (shown++ == 16) break;
                put(out, "; takes   {} = {}\n", a.key_name(k), values(e, NOBODY, 6));
            }
        }
        shown = 0;
        for (const auto& [k, v] : results(*routine)) {
            if (between(k, reg::FZ, reg::BANK_MODE)) continue;
            if (shown++ == 16) break;
            put(out, "; returns {} = {}\n", a.key_name(k), a.show(v, *routine));
        }
        for (const Run& r : cell_results(*routine)) {
            if (shown++ >= 16) break;
            put(out, "; returns {} = {}\n", name(r), run_text(r, r.contents[0], *routine, *routine));
        }
    }
    put(out, "{}:\n    ; scope {}, lane {}", label, s, sc.lane);
    if (!first) out += " (continued)";
    std::set<std::string> from;
    for (const ScopeId p : sc.parents) {
        if (!a.sc[p].instrs.empty()) from.insert(show_loc(a.sc[p].instrs.back().loc));
    }
    if (!from.empty()) out += ", from " + join(from, " ", [](const std::string& x) { return x; });
    if (const size_t all = copies_of(l).size(); all > 1 && !a.never_run.contains(s)) put(out, ", one of {} copies", all);
    if (a.never_run.contains(s)) {
        out += ", never runs: the conditions on the way here cannot all hold";
    } else if (!a.certain.contains(s)) {
        out += ", reached only through a guess";
    }
    for (const LoopInfo& lp : loops) {
        if (lp.header != s) continue;
        out += lp.iterations ? std::format(", loop: runs {} times", *lp.iterations) : ", loop";
    }
    out += '\n';
    if (!first || l != sc.loc) return;
    if (const Reentry* again = a.reentries.get(l)) {
        std::set<std::string> by;
        for (const JumpId id : again->from) by.insert(show_loc(a.jumps[id].loc));
        out += "    ; returns with another stack pointer lead here as well: " +
               join(by, " ", [](const std::string& x) { return x; }) + '\n';
    }
    // What was found out about the first byte, by those who come from there.
    std::set<std::string> versions;
    for (const ScopeId p : sc.parents) {
        for (const JumpId id : a.sc[p].jumps) {
            const Jump& j = a.jumps[id];
            if (j.kind != JumpKind::Code || !j.targets.contains(sc.loc)) continue;
            if (j.targets.size() == 1 && j.complete) continue;
            std::string text = std::format("one of {} instructions that can be here: {} = ${:02X}", j.targets.size(),
                                           a.show(j.dest, sc.func), a.versions[version_of(sc.loc)].last());
            if (j.problem) text += " (" + *j.problem + ")";
            versions.insert(std::move(text));
        }
    }
    for (const std::string& text : versions) put(out, "    ; {}\n", text);
    std::vector<E> syms;
    if (const auto* known = merged.get(s)) syms = *known;
    for (const E e : first_few(syms, 12)) put(out, "    ; {} = {}\n", a.show(e, sc.func), values(e, sc.func, 5));
    if (syms.size() > 12) put(out, "    ; and {} more symbols\n", syms.size() - 12);
    // Cells that paths disagree about without this being used anywhere.
    PMap unused = sc.phi_cells;
    for (const E e : syms) {
        if (const Key k = a.ar.node(e).b; k >= NREG) unused.erase(k);
    }
    const auto quiet = runs(unused, {});
    if (quiet.empty()) return;
    put(out, "    ; symbols that are not used directly: {}", join(first_few(quiet, 8), " ", [&](const Run& r) { return name(r); }));
    if (quiet.size() > 8) put(out, " and {} more", quiet.size() - 8);
    out += '\n';
}

/// The cells of a map, divided into runs for which every source holds the same.
std::vector<Report::Run> Report::runs(const PMap& where, const std::vector<const PMap*>& sources) const {
    std::vector<Run> out;
    const auto add = [&](Key k, int size, std::vector<PMap::Maybe> contents) {
        const Key last = k + ((Key{1} << size) - 1);
        // Symbolic addresses are no neighbors even if their numbers are.
        const bool joins = !out.empty() && !is_sym(k) && out.back().last + 1 == k && (k & 0xFFFF) != 0 &&
                           out.back().contents == contents;
        if (joins) {
            out.back().last = last;
        } else {
            out.push_back({k, last, std::move(contents)});
        }
    };
    where.each([&](Key key, int size, Content) {
        std::vector<Block> parts;
        std::vector<std::vector<PMap::Maybe>> contents;
        const Key count = is_sym(key) ? Key{1} << size : 1;
        for (Key n = 0; n < count; n++) parts.push_back({key + n, is_sym(key) ? 0 : size, {}});
        contents.resize(parts.size());
        for (const PMap* source : sources) {
            std::vector<Block> finer;
            std::vector<std::vector<PMap::Maybe>> more;
            std::vector<PMap::Maybe> held;
            for (size_t i = 0; i < parts.size(); i++) {
                source->within(parts[i].key, parts[i].size, [&](Key k, int n, PMap::Maybe c) {
                    finer.push_back({k, n, {}});
                    held.push_back(c);
                });
                // Most parts stay in one piece. With thousands of callers it takes minutes to copy
                // what each of the others holds.
                while (more.size() < finer.size()) {
                    more.push_back(more.size() + 1 < finer.size() ? contents[i] : std::move(contents[i]));
                    more.back().push_back(held[more.size() - 1]);
                }
            }
            parts = std::move(finer);
            contents = std::move(more);
        }
        std::vector<size_t> order(parts.size());
        for (size_t i = 0; i < order.size(); i++) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t x, size_t y) { return parts[x].key < parts[y].key; });
        for (const size_t i : order) add(parts[i].key, parts[i].size, std::move(contents[i]));
    });
    return out;
}

std::string Report::name(const Run& r) const {
    std::string s = a.key_name(r.first);
    if (r.first == r.last) return s;
    s.back() = '-';
    append_value(s, r.last & 0xFFFF, 4);
    return s + ']';
}

/// What a run holds in a state of routine `func`.
std::string Report::run_text(const Run& r, const PMap::Maybe& c, FuncId func, FuncId within) const {
    if (c && c->kind == 0) return a.show(c->id, within);
    if (c) return a.symbol_name({static_cast<Op>(c->kind), c->id, r.first, 0}, name(r), within);
    if (r.first == r.last) return a.show(initial(a.ar, a.origin(func), a.opt.cgb, r.first), within);
    const auto routine = a.origin(func).routine;
    return a.symbol_name({routine ? Op::In : Op::Init, routine.value_or(0), r.first, 0}, name(r), within);
}

/// Registers a routine leaves behind different from what it was given, as far as that can have an
/// effect.
Report::Written Report::results(FuncId id) const {
    const auto& sum = a.f[id].summary;
    Written out;
    if (!sum) return out;
    for (Key r = 0; r < NREG; r++) {
        const Node n = a.ar.node(sum->r[r]);
        const bool untouched = n.op == Op::In && n.a == id && n.b == r;
        if (r != reg::SP && !untouched && (!liveness || liveness->matters(id, r))) out.push_back({r, sum->r[r]});
    }
    return out;
}

/// The same for memory.
PMap Report::known_cells(FuncId id) const {
    const auto& sum = a.f[id].summary;
    if (!sum) return {};
    // What a call in here has left there is not certain: see `Analyzer::find_open_ends`.
    PMap known = sum->mem;
    a.open_cells.each([&](Key k, int size, Content) {
        for (Key n = 0; n < Key{1} << size; n++) {
            if (a.f[id].blurred.contains(k + n)) known.erase(k + n);
        }
    });
    if (!liveness) return known;
    const PMap all = known;
    all.each([&](Key k, int size, Content) {
        for (Key n = 0; n < Key{1} << size; n++) {
            if (!liveness->matters(id, k + n)) known.erase(k + n);
        }
    });
    return known;
}
std::vector<Report::Run> Report::cell_results(FuncId id) const {
    const PMap known = known_cells(id);
    return runs(known, {&known});
}

/// What a routine's callers pass to it, as far as any code reads it. Cells that they
/// all leave the same way are listed together, with `[*]` for the cell itself.
std::vector<Report::Inputs> Report::inputs_of(FuncId id) const {
    std::vector<Inputs> out;
    std::vector<const Site*> from;
    for (const SiteId x : a.f[id].callers) from.push_back(&a.sites[x]);
    if (from.empty()) return out;
    const auto add = [](std::vector<std::string>& to, std::string x) {
        if (!contains(to, x)) to.push_back(std::move(x));
    };
    for (Key r = 0; r < NREG; r++) {
        Inputs in{{a.key_name(r)}, {}};
        std::vector<E> seen;
        for (const Site* x : from) {
            const E v = x->state.r[r];
            if (contains(seen, v)) continue;
            seen.push_back(v);
            add(in.values, a.show(v));
        }
        out.push_back(std::move(in));
    }
    std::vector<const PMap*> maps;
    for (const Site* x : from) maps.push_back(&x->state.mem);
    std::map<std::vector<std::string>, size_t> known;
    for (const Run& r : runs(read, maps)) {
        // Nobody has touched it.
        if (std::none_of(r.contents.begin(), r.contents.end(), [](const auto& c) { return c.has_value(); })) continue;
        std::vector<std::string> values;
        std::set<std::tuple<bool, uint32_t, uint32_t>> seen;
        for (size_t i = 0; i < from.size(); i++) {
            const PMap::Maybe& c = r.contents[i];
            const auto routine = a.origin(from[i]->func).routine;
            if (!seen.emplace(c.has_value(), c ? c->kind : routine.has_value(), c ? c->id : routine.value_or(0)).second) {
                continue;
            }
            if (c && c->kind == 0) {
                add(values, a.show(c->id));
            } else {
                const Node n = c ? Node{static_cast<Op>(c->kind), c->id, r.first, 0}
                                 : Node{routine ? Op::In : Op::Init, routine.value_or(0), r.first, 0};
                add(values, a.symbol_name(n, "[*]", NOBODY));
            }
        }
        const auto [at, fresh] = known.emplace(values, out.size());
        if (fresh) out.push_back({{}, std::move(values)});
        out[at->second].names.push_back(name(r));
    }
    return out;
}

/// Where guessed code stores something else over an instruction in RAM than certain code has put
/// there (`Analyzer::not_counted`).
void Report::find_guessed_stores() {
    for (const auto& [at, by] : a.not_counted) {
        std::set<Loc> all = by.places;
        for (const ScopeId s : by.scopes) {
            for (size_t n = 0; n < a.sc[s].instrs.size(); n++) {
                const auto written = writes(effects_of(s, n));
                const auto here = [&, cell = a.plain_cell(at)](const Stored& w) { return w.key == cell; };
                if (std::any_of(written.begin(), written.end(), here)) all.insert(a.sc[s].instrs[n].loc);
            }
        }
        const RamByte& known = a.ram_code.at(at);
        if (all.empty() || known.restless) continue;
        for (const ScopeId s : live) {
            for (const Instr& i : a.sc[s].instrs) {
                if (i.addr() < 0x8000 || at < i.addr() || at >= i.addr() + i.len) continue;
                // If this is what it stores there, the way here says so.
                const auto& version = a.versions[version_of(i.loc)];
                if (version.at == i.addr() && version.last_at() == at && contains(known.guessed, version.last())) continue;
                guessed_stores[i.loc].insert(all.begin(), all.end());
            }
        }
    }
}

/// Stores through pointers that can reach the return addresses on the stack, going by the
/// addresses they can have. The analysis takes it that they do not: a program that wrote over
/// them would not get far. Those with an unknown address are not among them.
void Report::find_stack_stores() {
    std::vector<uint16_t> stack;
    a.call_stack.each([&](Key k, int size, Content) {
        for (Key n = 0; n < Key{1} << size; n++) stack.push_back(static_cast<uint16_t>(k + n));
    });
    FxSet<Loc> pushes;
    for (const ScopeId s : live) {
        for (const Instr& i : a.sc[s].instrs) {
            if (i.is_push() || i.flow().kind != Flow::Next) pushes.insert(i.loc);
        }
    }
    for (const auto& [l, lead] : leads) {
        if (!lead.writes || lead.unknown || pushes.contains(l)) continue;
        if (std::any_of(stack.begin(), stack.end(), [&](uint16_t x) { return lead.reach.contains(x); })) stack_stores.push_back(l);
    }
}

/// The analysis takes it that stores with an unknown address do not hit the cells it knows
/// something about. Follow such stores along the paths, to see which reads depend on that.
void Report::find_assumptions() {
    constexpr uint16_t ANYWHERE = 0xFFFF;
    constexpr int COPY = 5;
    for (const auto& [l, lead] : leads) {
        if (!lead.writes) continue;
        if (lead.unknown || !lead.reach.few()) {
            wild_stores.emplace(l, lead.unknown ? ANYWHERE : lead.reach.areas());
        } else if (lead.reach.leaves_work_ram()) {
            wild_stores.emplace(l, uint16_t{1 << COPY});
        }
    }
    if (wild_stores.empty() && a.passed_by.empty()) return;
    /// Marks a cell that only counts if it is executed. What else reads it knows of the store.
    constexpr Key CODE = 0x0200'0000;
    // By cell: the store that may have changed it since it was last written.
    const auto add = [](PMap& to, const PMap& more) {
        PMap both = more;
        both.overlay(to);
        if (both == to) return false;
        to = std::move(both);
        return true;
    };
    std::map<Loc, PMap> hits;
    for (const auto& [l, areas] : wild_stores) {
        PMap& m = hits[l];
        const auto part = [&](int area, uint16_t first, int size) {
            if ((areas >> area & 1) != 0) m.put(a.plain_cell(first), size, {1, l});
        };
        part(3, 0xA000, 13);
        part(4, 0xC000, 12);
        part(4, 0xD000, 12);
        // The copy ends before the sprites.
        part(COPY, 0xE000, 12);
        part(COPY, 0xF000, 11);
        part(COPY, 0xF800, 10);
        part(COPY, 0xFC00, 9);
        part(9, 0xFF80, 7);
    }
    PMap any_time;
    for (const auto& [l, cells] : a.passed_by) {
        PMap& m = hits[l];
        cells.each([&](Key k, int size, Content) { m.put(k | CODE, size, {1, l}); });
        add(any_time, m);
    }
    const auto read_at = [&](const Instr& i) -> std::optional<uint16_t> {
        if (!i.cb && i.op == 0xFA) return i.imm;
        if (!i.cb && i.op == 0xF0) return static_cast<uint16_t>(0xFF00 | (i.imm & 0xFF));
        const auto lead = leads.find(i.loc);
        const bool one =
            lead != leads.end() && lead->second.reads && !lead->second.unknown && lead->second.reach.size() == 1;
        return one ? std::optional(lead->second.reach.min()) : std::nullopt;
    };
    FxMap<FuncId, PMap> after, before;
    // First what each routine does by itself, then what its callers have done as well.
    for (const bool whole : {false, true}) {
        FxMap<ScopeId, PMap> in;
        std::set<ScopeId> todo(live.begin(), live.end());
        while (!todo.empty()) {
            const ScopeId s = *todo.begin();
            todo.erase(todo.begin());
            const Scope& sc = a.sc[s];
            PMap now = in[s];
            if (whole && a.at_entry(sc)) {
                add(now, before[sc.func]);
                if (a.f[sc.func].kind.tag == Kind::Interrupt) add(now, any_time);
            }
            for (size_t n = 0; n < sc.instrs.size(); n++) {
                const Instr& i = sc.instrs[n];
                const auto written = writes(effects_of(s, n));
                if (const auto at = whole ? read_at(i) : std::nullopt; at && *at >= 0xA000) {
                    const auto hit = now.get(a.plain_cell(*at));
                    // Nothing is claimed about what is unknown anyway, such as the upper half of a byte
                    // in the RAM of an MBC2.
                    const bool open = std::any_of(written.begin(), written.end(), [&](const Stored& w) {
                        if (w.key >= NREG) return false;
                        Node n = a.ar.node(w.e);
                        if (a.rom->keeps_half(*at)) {
                            n = a.ar.node(a.ar.bin(Op::And, a.ar.eval(w.e), a.ar.k(0x0F)));
                            if (n.op == Op::And) n = a.ar.node(n.a);
                        }
                        return n.op == Op::Vol || n.op == Op::Load || n.op == Op::Hw;
                    });
                    if (hit && !open) {
                        const auto [known, fresh] = relies_on.emplace(i.loc, hit->id);
                        if (!fresh) known->second = std::min(known->second, static_cast<Loc>(hit->id));
                    }
                }
                for (uint16_t k = 0; whole && i.addr() >= 0x8000 && k < i.len; k++) {
                    // Executing it reads it.
                    const Key cell = a.plain_cell(static_cast<uint16_t>(i.addr() + k));
                    auto hit = now.get(cell);
                    if (!hit) hit = now.get(cell | CODE);
                    if (hit) relies_on.emplace(i.loc, hit->id);
                }
                bool call = false;
                for (const SiteId x : sc.sites) {
                    if (a.sites[x].loc != i.loc) continue;
                    call = true;
                    const PMap then = now;
                    for (const FuncId g : a.sites[x].callees) {
                        if (whole && add(before[g], then)) {
                            for (const ScopeId e : a.f[g].scopes) {
                                if (first_effect.contains(e) && a.at_entry(a.sc[e])) todo.insert(e);
                            }
                        }
                        add(now, after[g]);
                    }
                }
                if (const auto hit = hits.find(i.loc); hit != hits.end()) add(now, hit->second);
                for (const Stored& w : written) {
                    if (call || !is_mem(w.key)) continue;
                    now.erase(a.leads.banks.any(w.key));
                    now.erase(a.leads.banks.any(w.key) | CODE);
                }
            }
            for (const Edge& e : sc.succ) {
                if (e.dead && !sc.dead) continue;
                if (a.sc[e.to].loc == EXIT) {
                    if (whole || !add(after[sc.func], now)) continue;
                    for (const SiteId x : a.f[sc.func].callers) {
                        if (first_effect.contains(a.sites[x].scope)) todo.insert(a.sites[x].scope);
                    }
                } else if (add(in[e.to], now) && first_effect.contains(e.to)) {
                    todo.insert(e.to);
                }
            }
        }
    }
}

static std::string register_names(uint32_t registers, bool flags = false) {
    std::string out;
    for (Key r = 0; r < reg::SP; r++) {
        if (!flags && between(r, reg::FZ, reg::SP)) continue;
        if ((registers >> r & 1) != 0) out += std::string(out.empty() ? "" : " ") + REGS[r];
    }
    return out;
}

/// The addresses a pointer can have, at most `max` runs of them.
std::string Report::lead_text(const Lead& lead, size_t max) const {
    const auto& all = lead.reach.runs();
    std::string s = lead.reach.certain() ? "" : "about ";
    s += join(first_few(all, max), " ", [](const auto& r) {
        return r.first == r.last ? std::format("${:04X}", r.first) : std::format("${:04X}-${:04X}", r.first, r.last);
    });
    if (all.size() > max) put(s, " and {} more", all.size() - max);
    // The runs of sets that small are exact.
    const auto step = uint32_t{lead.reach.common().low().mask} + 1;
    const bool gaps =
        std::any_of(all.begin(), all.end(), [&](const auto& r) { return r.last - r.first >= static_cast<int>(step); });
    if (step > 1 && gaps) put(s, " in steps of {}", step);
    if (lead.unknown) s += all.empty() ? "anywhere" : " or anywhere";
    return s;
}

/// What is said about one instruction: what it changes, and then when it jumps.
std::vector<std::string> Report::claims(ScopeId s, size_t n) const {
    const Kept& fx = effects_of(s, n);
    std::vector<std::string> all;
    for (const auto& [k, v] : shown(fx)) {
        if (!between(k, reg::FZ, reg::IME)) all.push_back(a.key_name(k) + " = " + a.show(v, a.sc[s].func));
    }
    if (fx.conditional) all.push_back("if " + cond({fx.cond, fx.wanted}, a.sc[s].func));
    return all;
}

/// If the listing shows one copy of an instruction, does it hold for the others too?
bool Report::copies_differ(ScopeId s, size_t n) const {
    const auto all = copies_of(a.sc[s].instrs[n].loc);
    if (a.never_run.contains(s) || all.size() < 2) return false;
    // The same symbol, only in another copy, says the same.
    const auto said = [&](ScopeId x, size_t i) {
        std::vector<std::string> texts = claims(x, i);
        // In RAM the instruction itself can be another one.
        const Instr& instr = a.sc[x].instrs[i];
        if (instr.addr() >= 0x8000) texts.push_back(std::format("{:02X} {:04X}", instr.op, instr.imm));
        for (std::string& t : texts) {
            std::string out;
            for (size_t at = 0; at < t.size(); at++) {
                if (t[at] != '\'') {
                    out += t[at];
                    continue;
                }
                while (at + 1 < t.size() && t[at + 1] >= '0' && t[at + 1] <= '9') at++;
            }
            t = std::move(out);
        }
        return texts;
    };
    const auto mine = said(s, n);
    return !mine.empty() && std::any_of(all.begin(), all.end(), [&](const auto& x) {
        return std::get<1>(x) != s && said(std::get<1>(x), std::get<2>(x)) != mine;
    });
}

/// Where a `ret` leads if that is known without solving a jump, and is not right behind the call
/// that it ends: the routine has put another address in the place of its return address.
std::vector<Loc> Report::leaves_for(ScopeId s, size_t n) const {
    const Scope& sc = a.sc[s];
    std::vector<Loc> out;
    const uint8_t op = sc.instrs[n].op;
    if (sc.instrs[n].cb || (op != 0xC9 && op != 0xD9 && (op & 0xE7) != 0xC0)) return out;
    for (const Edge& e : sc.succ) {
        const Loc to = a.sc[e.to].loc;
        if (e.kind != EdgeKind::Jump || e.dead || e.from != sc.instrs[n].loc || to == EXIT) continue;
        bool behind_call = false;
        for (Ctx ctx = sc.ctx; ctx != 0 && !behind_call; ctx = a.frames[ctx].parent) {
            const Loc site = a.frames[ctx].site;
            const bool near = static_cast<uint16_t>(addr_of(site) + 3 - addr_of(to)) <= 2;
            behind_call = near && (!is_banked(site) || !is_banked(to) || bank_of(site) == bank_of(to));
        }
        if (!behind_call) out.push_back(to);
    }
    sort_unique(out);
    return out;
}

std::string Report::instr_note(ScopeId s, size_t n) const {
    const Scope& sc = a.sc[s];
    const Kept& fx = effects_of(s, n);
    std::string out;
    const auto part = [&](const std::string& text) {
        if (!out.empty()) out += ", ";
        out += text;
    };
    for (const auto& [k, v] : shown(fx)) {
        if (between(k, reg::FZ, reg::IME)) continue;
        std::string text = a.show(v, sc.func);
        shorten(text);
        part(a.key_name(k) + " = " + text);
    }
    const bool differ = copies_differ(s, n);
    if (const auto lead = leads.find(sc.instrs[n].loc); lead != leads.end()) part("at " + lead_text(lead->second, 4));
    if (const auto doubt = relies_on.find(sc.instrs[n].loc); doubt != relies_on.end()) {
        part("(if " + show_loc(doubt->second) + " did not change it)");
    }
    if (const auto by = guessed_stores.find(sc.instrs[n].loc); by != guessed_stores.end()) {
        part("(code that is only a guess stores something else here: " + join(first_few(by->second, 4), " ", show_loc) +
             (by->second.size() > 4 ? std::format(" and {} more", by->second.size() - 4) : "") + ")");
    }
    if (fx.conditional) part("if " + cond({fx.cond, fx.wanted}, sc.func));
    if (const auto x = trusts.find(sc.instrs[n].loc); x != trusts.end()) {
        if (const std::string which = register_names(x->second); !which.empty()) {
            part("(if interrupt handlers restore " + which + ")");
        }
    }
    if (differ) part("(other copies differ)");
    const auto doubted = [&](ScopeId x) { return a.doubtful_returns.contains({x, sc.instrs[n].loc}); };
    const auto proof_in = [&](ScopeId x) { return doubted(x) ? Proof::Likely : Proof::Proven; };
    if (const auto& all = copies_of(sc.instrs[n].loc); doubted(s) || std::any_of(all.begin(), all.end(), [&](const auto& x) { return doubted(std::get<1>(x)); })) {
        part("(the stack can be outside of RAM)");
    }
    for (const JumpId id : sc.jumps) {
        const Jump& j = a.jumps[id];
        const bool sure = std::any_of(j.targets.begin(), j.targets.end(), [](const auto& t) { return t.second != Proof::Guess; });
        if (j.kind != JumpKind::Code || j.loc != sc.instrs[n].loc || j.complete || sure) continue;
        part("(not certain that this is what is here: " + j.problem.value_or("it was not worked out") + ")");
    }
    const Loc at = sc.instrs[n].loc;
    const auto mine = std::find_if(sc.jumps.begin(), sc.jumps.end(), [&](JumpId x) { return a.jumps[x].loc == at && a.jumps[x].kind != JumpKind::Code; });
    // Inlined code jumps somewhere else for each caller; list them all.
    Joined all;
    int copies = 0, unknown = 0;
    auto x = std::partition_point(jumps.begin(), jumps.end(), [&](JumpId y) { return a.jumps[y].loc < at; });
    for (; x != jumps.end() && a.jumps[*x].loc == at; ++x) {
        all.add(a.jumps[*x]);
        unknown += a.jumps[*x].targets.empty();
        copies++;
    }
    // In some copies a `ret` can lead elsewhere, and in others it simply returns.
    const Flow::Kind flow = sc.instrs[n].flow().kind;
    const bool is_ret = flow == Flow::Ret || flow == Flow::RetIf || flow == Flow::Reti;
    int others = 0;
    for (const auto& [_, copy, i] : copies_of(at)) {
        const auto ways = leaves_for(copy, i);
        for (const Loc to : ways) all.add(to, proof_in(copy));
        // One with a jump that was solved is counted already.
        const auto& solved = a.sc[copy].jumps;
        if (std::any_of(solved.begin(), solved.end(), [&](JumpId y) { return a.jumps[y].loc == at && a.jumps[y].kind != JumpKind::Code; })) continue;
        copies += !ways.empty();
        others += is_ret && ways.empty();
    }
    if (mine == sc.jumps.end()) {
        // A return like any other, at least here.
        const auto ways = leaves_for(s, n);
        if (!ways.empty()) part("to " + join(ways, " ", [&](Loc to) { return show_loc(to) + (doubted(s) ? "~" : ""); }));
        if (copies == 0 || (copies == 1 && !ways.empty())) return out;
    }
    const Jump* const jump = mine == sc.jumps.end() ? nullptr : &a.jumps[*mine];
    // The way here says what the operand is, and there is no other way.
    if (jump && jump->kind == JumpKind::Vector && a.ar.as_const(jump->dest) && copies == 1) return out;
    if (jump && jump->kind != JumpKind::BankedCall && jump->kind != JumpKind::BankedJump) {
        part("to " + a.show(jump->dest, sc.func));
    }
    const Targets& targets = all.targets;
    const std::string leads_to = join(first_few(targets, 24), " ", [](const auto& t) {
        return show_loc(t.first) + (t.second == Proof::Proven   ? ""
                                    : t.second == Proof::Likely ? "~"
                                    : t.second == Proof::Guess  ? "?"
                                                                : "!");
    });
    if (copies > 1) {
        const std::string which = others > 0 ? std::format("{} of {}", copies, copies + others) : std::format("all {}", copies);
        part(std::format("in {} copies: {}", which, targets.empty() ? "unknown" : leads_to));
        if (unknown > 0 && !targets.empty()) put(out, " and unknown in {}", unknown);
    } else if (!jump) {
        part("in another copy to " + (targets.empty() ? "an unknown place" : leads_to));
    } else if (targets.size() > 1 || (!targets.empty() && !a.ar.as_const(jump->dest))) {
        part("= " + leads_to);
    }
    if (const auto problem = all.problem(jump)) part("(" + *problem + ")");
    return out;
}

// ----- For other programs ---------------------------------------------------

/// In the order of `Op`, without the symbols at its start.
constexpr const char* OPERATORS[] = {
    "Concat",   "Add16",   "Hi",     "Lo",         "Add",        "Sub",       "And",     "Or",
    "Xor",      "Not",     "Swap",   "Rlc",        "Rrc",        "Shl",       "Shr",     "Sra",
    "Rl",       "Rr",      "Daa",    "PackF",      "IsZero",     "NotB",      "Bit",     "Pair",
    "CarryAdd", "HalfAdd", "Borrow", "HalfBorrow", "CarryAdd16", "HalfAdd16", "DaaCarry"};
static_assert(std::size(OPERATORS) == static_cast<size_t>(Op::DaaCarry) - static_cast<size_t>(Op::Concat) + 1);
constexpr const char* SYMBOLS[] = {"Const", "In", "Phi", "Out", "Vol", "Hw", "Init", "Load", "Long"};
static_assert(std::size(SYMBOLS) == static_cast<size_t>(Op::Concat));

const char* operator_name(Op op) {
    const size_t n = static_cast<size_t>(op);
    return n < std::size(SYMBOLS) ? SYMBOLS[n] : OPERATORS[n - std::size(SYMBOLS)];
}

void Report::symbol_file(std::ostream& to) const {
    std::map<Loc, std::string> names;
    for (const ScopeId s : live) {
        const Loc l = a.sc[s].loc;
        names.emplace(l, addr_of(l) >= 0x8000 ? "L_" + a.ram_name(l)
                                              : std::format("L_{:02X}_{:04X}", bank_of(l), addr_of(l)));
    }
    for (FuncId id = 0; id < a.f.size(); id++) {
        if (!a.f[id].retired) names.insert_or_assign(a.f[id].entry, a.routine_name(id));
    }
    for (const auto& [l, name] : names) {
        to << std::format("{:02X}:{:04X} {}\n", version_of(l) != 0 ? 0 : bank_of(l), addr_of(l), name);
    }
}

void Report::graph(std::ostream& to) const {
    std::vector<E> todo;
    FxSet<E> seen;
    const auto tree = [&](E e) {
        if (seen.insert(e)) todo.push_back(e);
        return std::to_string(e);
    };
    const auto conditions = [&](const Conds& conds) {
        return list(conds, [&](const auto& c) { return std::format("[{},{}]", tree(c.first), c.second); });
    };
    // A cell holds a tree, a symbol that belongs to it, or what it held at the start.
    const auto content = [&](const PMap::Maybe& c) -> std::string {
        if (!c) return "null";
        if (c->kind == 0) return tree(c->id);
        return std::format("{{\"op\":\"{}\",\"of\":{}}}", operator_name(static_cast<Op>(c->kind & 0xFF)), c->id);
    };
    const auto cells = [&](const PMap& m) {
        std::vector<std::string> out;
        m.each([&](Key k, int size, Content c) {
            out.push_back(std::format("{{\"first\":{},\"last\":{},\"holds\":{}}}", quote(a.key_name(k)),
                                      quote(a.key_name(k + (Key{1} << size) - 1)), content(c)));
        });
        return list(out, [](const std::string& x) { return x; });
    };
    std::string o = "{\"format\":\"gblanes graph 1\",\n\"scopes\":[\n";
    bool first = true;
    const auto next = [&] {
        if (!std::exchange(first, false)) o += ",\n";
        pour(o, to, POURED);
    };
    for (const ScopeId s : live) {
        const Scope& sc = a.sc[s];
        next();
        put(o, "{{\"id\":{},\"start\":{},\"routine\":{},\"possible\":{},\"symbols\":[", s, place(sc.loc), sc.func, !a.never_run.contains(s));
        std::vector<std::pair<std::string, const State*>> from;
        for (const ScopeId p : sc.parents) {
            for (const Edge& e : a.sc[p].succ) {
                if (e.to == s && (sc.dead || !e.dead)) from.emplace_back(std::to_string(p), &e.state);
            }
        }
        if (a.at_entry(sc)) from.emplace_back("null", &a.f[sc.func].init);
        bool any = false;
        for (Key r = 0; r < NREG; r++) {
            if ((sc.phi_regs >> r & 1) == 0) continue;
            if (std::exchange(any, true)) o += ',';
            put(o, "{{\"of\":{},\"from\":{}}}", quote(a.key_name(r)), list(from, [&](const auto& x) {
                return std::format("[{},{}]", x.first, tree(x.second->r[r]));
            }));
        }
        sc.phi_cells.each([&](Key k, int size, Content) {
            if (std::exchange(any, true)) o += ',';
            put(o, "{{\"of\":{},\"to\":{},\"from\":{}}}", quote(a.key_name(k)),
                quote(a.key_name(k + (Key{1} << size) - 1)), list(from, [&](const auto& x) {
                    PMap part;
                    x.second->mem.within(k, size, [&](Key k2, int n, PMap::Maybe c) {
                        if (c) part.put(k2, n, *c);
                    });
                    return std::format("[{},{}]", x.first, cells(part));
                }));
        });
        put(o, "],\"writes\":{},\"writes_behind\":{},\"conditions\":{},\"exits\":{}}}",
            list(sc.writes,
                 [&](const auto& w) { return std::format("[{},{}]", quote(a.key_name(w.first)), tree(w.second)); }),
            list(sc.wild_values, [&](const auto& w) { return std::format("[{},{}]", tree(w.first), tree(w.second)); }),
            conditions(sc.conds), list(sc.succ, [&](const Edge& e) {
                return std::format("{{\"to\":{},\"kind\":\"{}\",\"possible\":{},\"conditions\":{}}}",
                                   a.sc[e.to].loc == EXIT ? "null" : std::to_string(e.to), name_of(e.kind), !e.dead,
                                   conditions(e.conds));
            }));
    }
    o += "\n],\n\"routines\":[\n";
    first = true;
    for (FuncId id = 0; id < a.f.size(); id++) {
        const Func& func = a.f[id];
        if (func.retired) continue;
        next();
        put(o, "{{\"id\":{},\"name\":{},\"entry\":{},\"returns\":", id, quote(a.routine_name(id)), place(func.entry));
        if (func.summary) {
            std::vector<Key> regs(NREG);
            for (Key r = 0; r < NREG; r++) regs[r] = r;
            put(o, "{{\"registers\":{},\"cells\":{}}}}}",
                list(regs,
                     [&](Key r) { return std::format("[{},{}]", quote(a.key_name(r)), tree(func.summary->r[r])); }),
                cells(func.summary->mem));
        } else {
            o += "null}";
        }
    }
    o += "\n],\n\"trees\":[\n";
    first = true;
    while (!todo.empty()) {
        const E e = todo.back();
        todo.pop_back();
        const Node n = a.ar.node(e);
        next();
        put(o, "{{\"id\":{},\"op\":\"{}\"", e, operator_name(n.op));
        const auto key = [&](Key k) {
            // What is behind an address.
            if (is_sym(k)) put(o, ",\"behind\":{}", tree(k & ~SYM));
            else put(o, ",\"key\":{}", quote(a.key_name(k)));
        };
        switch (n.op) {
            case Op::Const: put(o, ",\"value\":{}", n.a); break;
            case Op::In: put(o, ",\"routine\":{}", n.a); key(n.b); break;
            case Op::Phi: put(o, ",\"scope\":{}", n.a); key(n.b); break;
            case Op::Out:
                put(o, ",\"call\":{}", place(a.sites[n.a].loc));
                if (a.sites[n.a].step > 0) put(o, ",\"step\":{}", a.sites[n.a].step);
                key(n.b);
                break;
            case Op::Vol: put(o, ",\"before\":{},\"when\":{}", tree(n.a), quote(a.ar.show_when(n.c))); key(n.b); break;
            case Op::Hw: put(o, ",\"register\":{},\"when\":{}", n.a, quote(a.ar.show_when(n.b))); break;
            case Op::Init: key(n.a); break;
            case Op::Load: put(o, ",\"args\":[{},{}],\"when\":{}", tree(n.a), tree(n.b), quote(a.ar.show_when(n.c))); break;
            case Op::Long: put(o, ",\"args\":[{}]", tree(n.c)); break;
            default: {
                const int count = arity(n.op);
                o += ",\"args\":[" + tree(n.a);
                if (count >= 2) o += "," + tree(n.b);
                if (count >= 3) o += "," + tree(n.c);
                o += ']';
            }
        }
        o += '}';
    }
    o += "\n]}\n";
    pour(o, to, 0);
}

// ----- JSON -----------------------------------------------------------------

void Report::json(std::ostream& to) const {
    const auto maybe = [](const auto& x, auto f) { return x ? f(*x) : std::string("null"); };
    const auto text = [](const std::string& s) { return quote(s); };
    const auto global = [&](uint16_t cell) {
        return globals.contains(cell) && !hardware(cell) ? ",\"global\":" + quote(address_name(cell)) : std::string();
    };
    std::string o = "{\n";
    put(o, "\"rom\":{{\"title\":{},\"controller\":\"{}\",\"banks\":{},\"model\":\"{}\"}},\n", quote(a.rom->title),
        name_of(a.rom->mbc), a.rom->banks, a.opt.cgb ? "cgb" : "dmg");
    put(o, "\"incomplete\":{},\n", maybe(a.stopped, text));
    const auto section = [&](const char* name, const auto& items, auto row) {
        put(o, "\"{}\":[\n", name);
        bool first = true;
        for (const auto& x : items) {
            if (!first) o += ",\n";
            first = false;
            row(x);
            pour(o, to, POURED);
        }
        o += "\n]";
    };
    const auto entries = [&](const Written& items, FuncId within) {
        return join(items, ",", [&](const Stored& x) {
            return quote(a.key_name(x.key)) + ":" + quote(a.show(x.e, within));
        });
    };

    const auto ends = lane_ends();
    size_t lane = 0;
    section("lanes", a.lanes, [&](const Lane& l) {
        put(o, "{{\"id\":{},\"kind\":\"{}\",\"start\":{},\"from\":{},\"condition\":{},\"end\":{}}}", lane,
            name_of(l.kind), place(l.start), maybe(l.from, place),
            maybe(l.cond, [&](const auto& c) { return quote(cond(c, NOBODY)); }), quote(ends[lane]));
        lane++;
    });
    o += ",\n";

    std::vector<FuncId> routines;
    for (FuncId id = 0; id < a.f.size(); id++) {
        if (!a.f[id].retired) routines.push_back(id);
    }
    section("routines", routines, [&](FuncId id) {
        const Func& func = a.f[id];
        std::set<Loc> calls;
        for (const SiteId s : func.callers) calls.insert(a.sites[s].loc);
        std::vector<ScopeId> scopes;
        for (const ScopeId s : func.scopes) {
            if (first_effect.contains(s)) scopes.push_back(s);
        }
        std::string left = entries(results(id), id);
        for (const Run& r : cell_results(id)) {
            if (!left.empty()) left += ',';
            left += quote(name(r)) + ":" + quote(run_text(r, r.contents[0], id, id));
        }
        const auto open = a.open_ends.find(id);
        put(o,
            "{{\"id\":{},\"name\":{},\"entry\":{},\"kind\":\"{}\",\"returns\":{},\"open_at\":{},\"inlined\":{},"
            "\"called_from\":{},\"inputs\":{},\"results\":{{{}}},\"scopes\":{}}}",
            id, quote(a.routine_name(id)), place(func.entry), name_of(func.kind), func.summary.has_value(),
            open == a.open_ends.end() ? "null" : place(open->second), func.inlined, list(calls, place), list(inputs_of(id), [&](const Inputs& in) {
                return std::format("{{\"of\":{},\"values\":{}}}", list(in.names, text), list(in.values, text));
            }), left, list(scopes, number));
    });
    o += ",\n";

    section("scopes", live, [&](ScopeId s) {
        const Scope& sc = a.sc[s];
        std::vector<Loc> chain;
        for (Ctx c = sc.ctx; c != 0; c = a.frames[c].parent) chain.push_back(a.frames[c].site);
        std::map<Key, E> writes;
        for (size_t n = 0; n < sc.instrs.size(); n++) {
            for (const auto& [k, v] : this->writes(effects_of(s, n))) writes.insert_or_assign(k, v);
        }
        Written written;
        for (const auto& [k, v] : writes) written.push_back({k, v});
        put(o,
            "{{\"id\":{},\"start\":{},\"end\":{},\"routine\":{},\"lane\":{},\"inlined_at\":{},\"possible\":{},"
            "\"guess\":{},\"parents\":{},\"conditions\":{},",
            s, place(sc.loc), sc.instrs.empty() ? "null" : place(sc.instrs.back().loc), sc.func, sc.lane,
            list(chain, place), !a.never_run.contains(s), !a.certain.contains(s), list(sc.parents, number),
            list(sc.conds, [&](const auto& c) { return quote(cond(c, sc.func)); }));
        if (version_of(sc.loc) != 0) put(o, "\"version\":{},", a.versions[version_of(sc.loc)].name);
        o += "\"symbols\":{";
        bool any = false;
        const auto symbol = [&](const std::string& what, const std::vector<std::string>& alternatives) {
            if (std::exchange(any, true)) o += ',';
            o += quote(what) + ":" + list(alternatives, quote_text);
        };
        // Every parent's version, whether the code uses the symbol or not.
        std::vector<const State*> from;
        for (const Edge* e : a.arrivals(s)) from.push_back(&e->state);
        if (a.at_entry(sc)) from.push_back(&a.f[sc.func].init);
        const auto note = [](std::vector<std::string>& to, std::string x) {
            if (!contains(to, x)) to.push_back(std::move(x));
        };
        for (Key r = 0; r < NREG; r++) {
            if ((sc.phi_regs >> r & 1) == 0) continue;
            std::vector<std::string> alternatives;
            for (const State* st : from) {
                const Node n = a.ar.node(st->r[r]);
                if (n.op != Op::Phi || n.a != s || n.b != r) note(alternatives, a.show(st->r[r], sc.func));
            }
            symbol(a.key_name(r), alternatives);
        }
        std::vector<const PMap*> maps;
        for (const State* st : from) maps.push_back(&st->mem);
        for (const Run& r : runs(sc.phi_cells, maps)) {
            std::vector<std::string> alternatives;
            for (const auto& c : r.contents) {
                if (c != Content{static_cast<uint32_t>(Op::Phi), s}) note(alternatives, run_text(r, c, sc.func, sc.func));
            }
            symbol(name(r), alternatives);
        }
        o += "},\"writes\":{";
        o += entries(written, sc.func);
        o += '}';
        o += ",\"exits\":";
        o += list(sc.succ, [&](const Edge& e) {
            return std::format("{{\"to\":{},\"kind\":\"{}\",\"possible\":{}}}",
                               a.sc[e.to].loc == EXIT ? "null" : std::to_string(e.to), name_of(e.kind), !e.dead);
        });
        put(o, ",\"problem\":{}}}", maybe(end_text(s), text));
    });
    o += ",\n";

    section("loops", loops, [&](const LoopInfo& l) {
        put(o, "{{\"routine\":{},\"header\":{},\"at\":{},\"scopes\":{},\"iterations\":{}}}", l.func, l.header,
            place(a.sc[l.header].loc), list(l.body, number), maybe(l.iterations, number));
    });
    o += ",\n";

    // Also a `ret` to an address that the program has put there itself.
    using Way = std::variant<JumpId, std::pair<ScopeId, size_t>>;
    std::vector<Way> ways(jumps.begin(), jumps.end());
    for (const ScopeId s : live) {
        for (size_t n = 0; n < a.sc[s].instrs.size(); n++) {
            if (!leaves_for(s, n).empty()) ways.emplace_back(std::pair{s, n});
        }
    }
    section("indirect_jumps", ways, [&](const Way& way) {
        if (const auto* known = std::get_if<1>(&way)) {
            const auto& [s, n] = *known;
            const bool doubted = a.doubtful_returns.contains({s, a.sc[s].instrs[n].loc});
            const char* const proof = name_of(doubted ? Proof::Likely : Proof::Proven);
            put(o,
                "{{\"at\":{},\"scope\":{},\"routine\":{},\"kind\":\"{}\",\"destination\":null,\"bank\":null,"
                "\"targets\":{},\"complete\":{},\"problem\":{}}}",
                place(a.sc[s].instrs[n].loc), s, a.sc[s].func, name_of(JumpKind::Ret),
                list(leaves_for(s, n),
                     [&](Loc to) { return std::format("{{\"to\":{},\"proof\":\"{}\"}}", place(to), proof); }),
                !doubted && !end_text(s), doubted ? quote("the stack can be outside of RAM") : std::string("null"));
            return;
        }
        const Jump& j = a.jumps[std::get<0>(way)];
        Joined own;
        own.add(j);
        put(o,
            "{{\"at\":{},\"scope\":{},\"routine\":{},\"kind\":\"{}\",\"destination\":{},\"bank\":{},"
            "\"targets\":{},\"complete\":{},\"problem\":{}}}",
            place(j.loc), j.scope, j.func, name_of(j.kind), quote(a.show(j.dest)), quote(a.show(j.bank)),
            list(j.targets, [](const auto& t) {
                return std::format("{{\"to\":{},\"proof\":\"{}\"}}", place(t.first), name_of(t.second));
            }),
            j.has_all(), maybe(own.problem(&j), text));
    });
    o += ",\n";

    // Instructions in RAM that are not always the same, or not certain.
    section("ram_code", uncertain, [&](JumpId id) {
        const Jump& j = a.jumps[id];
        put(o, "{{\"at\":{},\"scope\":{},\"routine\":{},\"byte\":{},\"instructions\":{},\"complete\":{},\"problem\":{}}}",
            place(j.loc), j.scope, j.func, quote(a.show(j.dest)), list(j.targets, [&](const auto& t) {
                const Analyzer::Version& version = a.versions[version_of(t.first)];
                return std::format("{{\"opcode\":{},\"version\":{},\"proof\":\"{}\"}}", version.op, version.name,
                                   name_of(t.second));
            }),
            j.complete, maybe(j.problem, text));
    });
    o += ",\n";

    // The ones the code uses. Scope symbols are listed with their scopes, all of
    // them, and inputs with their routines.
    std::vector<E> others;
    for (const E e : symbol_order) {
        if (a.ar.node(e).op != Op::Phi) others.push_back(e);
    }
    section("symbols", others, [&](E e) {
        const Node n = a.ar.node(e);
        const Key k = n.op == Op::Init ? n.a : n.b;
        put(o, "{{\"name\":{},\"kind\":\"{}\",\"values\":{}{}}}", quote(a.show(e)), name_of(n.op),
            list(definitions_of(e), [&](E v) { return quote(a.show(v)); }),
            n.op != Op::Hw && is_mem(k) ? global(static_cast<uint16_t>(k)) : "");
    });
    o += ",\n";

    section("pointers", leads, [&](const auto& x) {
        const auto& [l, lead] = x;
        put(o, "{{\"at\":{},\"access\":\"{}\",\"addresses\":{},\"leads_to\":{},\"estimated\":{},\"unknown\":{}{}}}", place(l),
            !lead.writes ? "read" : lead.reads ? "read and write" : "write", list(first_few(lead.addresses, 16), text),
            list(lead.reach.runs(), [](const auto& r) {
                return r.first == r.last ? std::format("\"${:04X}\"", r.first)
                                         : std::format("\"${:04X}-${:04X}\"", r.first, r.last);
            }),
            !lead.reach.certain(), lead.unknown, lead.only() ? global(a.rom->first_address(lead.reach.min())) : "");
    });
    o += ",\n";

    // What is read there is only right if the store missed it.
    section("assumptions", relies_on, [&](const auto& x) {
        put(o, "{{\"at\":{},\"missed_by\":{}}}", place(x.first), place(x.second));
    });
    o += ",\n";
    // What is in RAM there is only certain if code that is a guess does not run.
    section("guessed_stores", guessed_stores, [&](const auto& x) {
        put(o, "{{\"at\":{},\"by\":{}}}", place(x.first), list(x.second, place));
    });
    o += ",\n";
    section("trusted_handlers", trusts, [&](const auto& x) {
        put(o, "{{\"at\":{},\"restore\":{}}}", place(x.first), quote(register_names(x.second, true)));
    });
    // The names in the listing. The texts in this file have addresses and are not changed by names.
    for (const bool registers : {false, true}) {
        auto cells = globals;
        std::erase_if(cells, [&](const auto& x) { return (hardware(x.first) != nullptr) != registers; });
        o += ",\n";
        section(registers ? "hardware" : "globals", cells, [&](const auto& x) {
            const auto& [cell, stores] = x;
            put(o, "{{\"name\":{},\"address\":\"${:04X}\",\"cell\":{},\"possible\":{},\"guess\":{},\"stored_at\":{}}}",
                quote(address_name(cell)), cell, quote(a.key_name(mem_key(0, cell))), stores.begin()->first != Chance::Never,
                stores.begin()->first != Chance::Certain, list(stores, [](const auto& s) { return place(s.second); }));
        });
    }
    o += "\n}\n";
    pour(o, to, 0);
}

// ----- Summary --------------------------------------------------------------

std::string Report::summary() const {
    const Code code = this->code();
    // Instructions can overlap, so count each byte once.
    size_t bytes = 0;
    Loc counted = 0;
    for (const auto& [l, where] : code) {
        if (addr_of(l) >= 0x8000) continue;
        const Loc end = l + a.sc[where.first].instrs[where.second].len;
        if (end > std::max(l, counted)) bytes += end - std::max(l, counted);
        counted = std::max(counted, end);
    }
    std::string o;
    const auto routines = std::count_if(a.f.begin(), a.f.end(), [](const Func& x) { return !x.retired; });
    std::set<FuncId> inlined;
    for (size_t n = 1; n < a.frames.size(); n++) inlined.insert(a.frames[n].func);
    put(o, "{}: {}, {} banks, analysed as {}\n", a.rom->title, name_of(a.rom->mbc), a.rom->banks,
        a.opt.cgb ? "Color" : "DMG");
    put(o, "{} passes, {} lanes, {} scopes, {} routines ({} walked inside their callers)\n", a.passes, a.lanes.size(),
        live.size(), routines, inlined.size());
    put(o, "{} bytes of ROM are code ({:.1f}%), {} instructions\n", bytes,
        static_cast<double>(bytes) * 100.0 / static_cast<double>(a.rom->data.size()), code.size());
    if (a.stopped) put(o, "INCOMPLETE: {}; code, values and symbols may be missing or wrong\n", *a.stopped);
    const auto fixed = std::count_if(loops.begin(), loops.end(), [](const LoopInfo& l) { return l.iterations; });
    put(o, "{} loops, {} of them run in full\n", loops.size(), fixed);
    std::vector<std::string> ints;
    for (const Func& x : a.f) {
        if (x.kind.tag == Kind::Interrupt && !x.retired) ints.push_back(INTERRUPTS[x.kind.n]);
    }
    put(o, "Interrupts that can be enabled: {}\n",
        ints.empty() ? "none" : join(ints, ", ", [](const std::string& x) { return x; }));
    for (size_t n = 0; n < a.handlers.registers.size(); n++) {
        const uint32_t lost = a.handlers.registers[n], maybe = a.maybe_lost[n] & ~lost;
        if (lost != 0) put(o, "  {} does not restore {}\n", INTERRUPTS[n], register_names(lost, true));
        if (maybe != 0) {
            put(o, "  {} is taken to restore {}; code that is only a guess says otherwise\n", INTERRUPTS[n],
                register_names(maybe, true));
        }
    }

    // The same instruction can appear once per caller it was inlined into.
    struct Spot {
        Joined all;
        const std::string* problem = nullptr;
    };
    std::map<Loc, Spot> spots;
    for (const JumpId id : jumps) {
        const Jump& j = a.jumps[id];
        // A routine walked inside its callers is judged there.
        const bool own = a.sc[j.scope].ctx == 0 && a.f[j.func].inlined;
        if (own && j.targets.empty()) continue;
        Spot& x = spots[j.loc];
        x.all.add(j);
        if (j.targets.empty() && !x.problem && j.problem) x.problem = &*j.problem;
    }
    size_t guessed = 0, likely = 0, witnessed = 0;
    std::vector<std::pair<Loc, const std::string*>> lost;
    for (const auto& [l, x] : spots) {
        const auto has = [&t = x.all.targets](Proof p) {
            return std::any_of(t.begin(), t.end(), [p](const auto& y) { return y.second == p; });
        };
        if (x.all.targets.empty()) {
            lost.emplace_back(l, x.problem);
        } else if (has(Proof::Guess)) {
            guessed++;
        } else if (has(Proof::Likely)) {
            likely++;
        } else if (has(Proof::Witnessed)) {
            witnessed++;
        }
    }
    put(o, "{} indirect jumps: {} proven, {} likely, {} guessed, {} unresolved\n", spots.size(),
        spots.size() - guessed - likely - witnessed - lost.size(), likely, guessed, lost.size());
    if (witnessed > 0) put(o, "  {} more only seen in play\n", witnessed);
    for (const auto& [l, problem] : first_few(lost, 12)) {
        put(o, "  unresolved at {}: {}\n", show_loc(l), problem ? *problem : "not evaluated");
    }
    if (lost.size() > 12) put(o, "  and {} more\n", lost.size() - 12);

    if (!relies_on.empty()) {
        std::map<Loc, size_t> blamed;
        for (const auto& [_, store] : relies_on) blamed[store]++;
        put(o, "{} reads are only right if a store with an unknown address missed the cell: ", relies_on.size());
        std::vector<std::pair<size_t, Loc>> order;
        for (const auto& [store, n] : blamed) order.emplace_back(n, store);
        std::sort(order.begin(), order.end(), [](const auto& x, const auto& y) {
            return x.first != y.first ? x.first > y.first : x.second < y.second;
        });
        put(o, "{}{}\n",
            join(first_few(order, 4), ", ",
                 [](const auto& x) { return std::format("{} at {}", x.first, show_loc(x.second)); }),
            order.size() > 4 ? std::format(" and {} more stores", order.size() - 4) : "");
    }
    if (!stack_stores.empty()) {
        put(o, "{} stores through pointers can reach the stack; it is assumed that they do not change a return address: {}{}\n",
            stack_stores.size(), join(first_few(stack_stores, 4), " ", show_loc),
            stack_stores.size() > 4 ? std::format(" and {} more", stack_stores.size() - 4) : "");
    }
    if (!a.stack_lost.empty()) {
        put(o, "{} calls and pushes use a stack that is not in RAM, or not always, and what is said about them takes it to be there: {}{}\n", a.stack_lost.size(),
            join(first_few(a.stack_lost, 8), " ", show_loc), a.stack_lost.size() > 8 ? " ..." : "");
    }
    std::set<Loc> doubtful;
    for (const JumpId id : uncertain) {
        const Targets& all = a.jumps[id].targets;
        const bool sure = std::any_of(all.begin(), all.end(), [](const auto& t) { return t.second != Proof::Guess; });
        if (!a.jumps[id].complete && !sure) doubtful.insert(in_version(0, addr_of(a.jumps[id].loc)));
    }
    if (!doubtful.empty()) {
        put(o, "{} instructions in RAM may be others than are known: {}{}\n", doubtful.size(),
            join(first_few(doubtful, 8), " ", show_loc), doubtful.size() > 8 ? " ..." : "");
    }
    std::set<Loc> overwritten;
    for (const ScopeId s : live) {
        for (const Instr& i : a.sc[s].instrs) {
            if (a.certain.contains(s) && guessed_stores.contains(i.loc)) overwritten.insert(in_version(0, i.addr()));
        }
    }
    if (!overwritten.empty()) {
        put(o, "{} instructions in RAM are only certain if code that is a guess does not store something else there: {}{}\n",
            overwritten.size(), join(first_few(overwritten, 8), " ", show_loc), overwritten.size() > 8 ? " ..." : "");
    }
    if (a.copied_cells > Analyzer::MAX_COPIED) {
        put(o, "too much was copied to RAM to remember which bytes belong together; there can be more versions of code there than are real\n");
    }
    // All of them, because the numbers that are shown for them are not all that can be there.
    std::vector<std::pair<uint16_t, uint16_t>> restless;
    size_t swinging = 0;
    for (const auto& [at, known] : a.ram_code) {
        if (!known.restless || !a.code_used.contains(at)) continue;
        swinging++;
        if (!restless.empty() && restless.back().second + 1 == at) restless.back().second = at;
        else restless.emplace_back(at, at);
    }
    if (swinging > 0) {
        put(o, "{} bytes of code in RAM kept changing from pass to pass, so they count as not certain; more can be there than is shown: {}\n",
            swinging, join(restless, " ", [](const auto& r) {
                return std::format("${:04X}", r.first) + (r.second != r.first ? std::format("-${:04X}", r.second) : "");
            }));
    }

    if (a.given_up > 0) {
        put(o, "Working out values took too long: {} stores through pointers were given up on, and more addresses are unknown than would have to be\n",
            a.given_up);
    }
    if (a.less_exact > 0) {
        put(o, "Values were followed less exactly to save time: {} cells and stacks count with everything that is stored there, or as unknown\n",
            a.less_exact);
    } else if (a.less_exact_passes > 0) {
        put(o, "Values were followed less exactly to save time in {} earlier passes, but not in the last one; jump targets found there were kept\n",
            a.less_exact_passes);
    }

    std::array<size_t, 3> unused{};
    for (size_t n = 0; n < unused.size(); n++) unused[n] = all_results[n] - used_results[n];
    put(o, "{} results of routines are left out because they have no effect after a return: {} of {} registers, {} of {} flags, {} of {} cells in work RAM and high RAM\n",
        unused[0] + unused[1] + unused[2], unused[0], all_results[0], unused[1], all_results[1], unused[2], all_results[2]);

    size_t one = 0, several = 0, estimated = 0, unknown = 0;
    for (const auto& [_, lead] : leads) {
        (lead.unknown ? unknown : !lead.reach.certain() ? estimated : lead.reach.size() == 1 ? one : several)++;
    }
    put(o, "{} instructions use a computed address: {} always the same one, {} one of several, {} estimated, {} unknown\n",
        leads.size(), one, several, estimated, unknown);

    constexpr std::pair<End::Tag, const char*> TROUBLE[] = {
        {End::Illegal, "lanes ran into illegal opcodes or unused space"},
        {End::GaveUp, "scopes did not settle"},
        {End::NoCode, "lanes ran into RAM with unknown contents"},
    };
    for (const auto& [what, text] : TROUBLE) {
        std::set<Loc> at;
        for (const ScopeId s : live) {
            const Scope& sc = a.sc[s];
            if (sc.end.tag == what && !sc.dead) at.insert(sc.instrs.empty() ? sc.loc : sc.instrs.back().loc);
        }
        if (at.empty()) continue;
        put(o, "{} {}: {}{}\n", at.size(), text, join(first_few(at, 8), " ", show_loc), at.size() > 8 ? " ..." : "");
    }
    return o;
}

}  // namespace gblanes
