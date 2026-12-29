// Names for memory cells: which of them get one, and where the listing has it.
//
// A cell that an instruction stores to through an address that is the same every time is a
// global: a variable that the program calls by its address. The listing defines a name for each
// of them and uses it instead of the address, and in the same way for hardware registers. Cells
// that are only read, or only reached through computed addresses, are left as they are.
//
// All texts are made with addresses first, and `with_names` puts the names into the finished
// ones. So the JSON, where a text is cut off, and the order of texts do not depend on them.

#include "output.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <string_view>

namespace gblanes {

namespace {

/// Whether an instruction stores something at an address that is in it or in a register. What
/// calls and `push` store goes wherever the stack is.
bool is_store(const Instr& i) {
    // `bit` only reads.
    if (i.cb) return (i.op & 7) == 6 && i.op >> 6 != 1;
    switch (i.op) {
        case 0x02: case 0x08: case 0x12: case 0x22: case 0x32: case 0x34: case 0x35: case 0x36:
        case 0xE0: case 0xE2: case 0xEA:
            return true;
        default: return i.op >= 0x70 && i.op < 0x78 && i.op != 0x76;
    }
}

/// The register pair that an instruction sets to a number: 0 BC, 1 DE, 2 HL.
std::optional<int> pair_loaded(const Instr& i) {
    return !i.cb && (i.op == 0x01 || i.op == 0x11 || i.op == 0x21) ? std::optional(i.op >> 4) : std::nullopt;
}

/// Where the two halves of a number are, some time after it was loaded into a pair of registers.
struct Trail {
    enum Half : uint8_t { OTHER, HIGH, LOW };
    /// What is in `A`, `B`, `C`, `D`, `E`, `H` and `L`.
    std::array<Half, 7> in{};
    /// What was pushed since then, two for each time. Below that can be anything.
    std::vector<Half> saved;
    auto operator<=>(const Trail&) const = default;

    static Trail start(int pair) {
        Trail t;
        t.set_pair(pair, HIGH, LOW);
        return t;
    }
    bool is_lost() const {
        const auto other = [](Half x) { return x == OTHER; };
        return std::all_of(in.begin(), in.end(), other) && std::all_of(saved.begin(), saved.end(), other);
    }
    bool is_in(int pair) const { return in[reg::B + 2 * pair] == HIGH && in[reg::C + 2 * pair] == LOW; }
    void set_pair(int pair, Half high, Half low) {
        in[reg::B + 2 * pair] = high;
        in[reg::C + 2 * pair] = low;
    }
    void push(Half high, Half low) {
        // Code that is only a guess can push forever. What is forgotten counts as something else.
        constexpr size_t MAX_SAVED = 32;
        if (saved.size() == MAX_SAVED) saved.erase(saved.begin(), saved.begin() + 2);
        saved.push_back(high);
        saved.push_back(low);
    }
    std::pair<Half, Half> pop() {
        if (saved.empty()) return {OTHER, OTHER};
        const std::pair out(saved[saved.size() - 2], saved.back());
        saved.resize(saved.size() - 2);
        return out;
    }
    void pass(const Instr& i);
};

/// Go past an instruction that is no jump, call or return.
void Trail::pass(const Instr& i) {
    constexpr int SP = 3, AF = 3, HL = 2, INDIRECT = 6;
    const int y = i.op >> 3 & 7, z = i.op & 7, pair = i.op >> 4 & 3;
    const auto number = [](int r8) { return r8 == 7 ? uint32_t{reg::A} : reg::B + static_cast<uint32_t>(r8); };
    const auto lose = [&](int r8) {
        if (r8 != INDIRECT) in[number(r8)] = OTHER;
    };
    const auto lose_pair = [&](int p) {
        if (p == SP) saved.clear();
        else set_pair(p, OTHER, OTHER);
    };
    const auto calculate = [&] {
        // `cp` leaves A as it is.
        if (y != 7) in[reg::A] = OTHER;
    };
    if (i.cb) {
        if (i.op >> 6 != 1) lose(z);
    } else if (i.op < 0x40) {
        switch (z) {
            case 1: lose_pair((y & 1) != 0 ? HL : pair); break;
            case 2:
                if ((y & 1) != 0) in[reg::A] = OTHER;
                if (pair >= HL) lose_pair(HL);
                break;
            case 3: lose_pair(pair); break;
            case 4: case 5: case 6: lose(y); break;
            case 7:
                if (y < 6) in[reg::A] = OTHER;
                break;
            default: break;
        }
    } else if (i.op < 0x80) {
        if (y != INDIRECT) in[number(y)] = z == INDIRECT ? OTHER : in[number(z)];
    } else if (i.op < 0xC0 || z == 6) {
        calculate();
    } else if (i.is_push()) {
        if (pair == AF) push(in[reg::A], OTHER);
        else push(in[reg::B + 2 * pair], in[reg::C + 2 * pair]);
    } else if (i.is_pop()) {
        const auto [high, low] = pop();
        if (pair == AF) in[reg::A] = high;
        else set_pair(pair, high, low);
    } else if (i.op == 0xF0 || i.op == 0xF2 || i.op == 0xFA) {
        in[reg::A] = OTHER;
    } else if (i.op == 0xF8) {
        lose_pair(HL);
    } else if (i.op == 0xE8 || i.op == 0xF9) {
        lose_pair(SP);
    }
}

bool is_digit(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'); }

/// The address that starts at `at`, if there is one.
std::optional<uint16_t> address_at(std::string_view text, size_t at) {
    if (text.size() - at < 5 || text[at] != '$') return std::nullopt;
    uint16_t out = 0;
    for (const char c : text.substr(at + 1, 4)) {
        if (!is_digit(c)) return std::nullopt;
        out = static_cast<uint16_t>(out << 4 | (c <= '9' ? c - '0' : c - 'A' + 10));
    }
    return out;
}

/// The hardware registers by the names that texts have for them.
const std::map<std::string_view, uint16_t>& registers_by_name() {
    static const auto all = [] {
        std::map<std::string_view, uint16_t> out;
        for (uint32_t at = 0xFF00; at <= 0xFFFF; at++) {
            if (const char* name = hardware(static_cast<uint16_t>(at))) out.emplace(name, static_cast<uint16_t>(at));
        }
        return out;
    }();
    return all;
}

}  // namespace

/// Look at every store. It counts if it changes the same cell in all copies of the code, whether
/// the address is in the instruction or in a register.
void Report::find_globals() {
    struct Store {
        std::set<uint16_t> cells;
        bool same = true;
        Chance chance = Chance::Never;
    };
    std::map<Loc, Store> stores;
    for (const ScopeId s : live) {
        const auto& instrs = a.sc[s].instrs;
        const Chance chance = a.never_run.contains(s)  ? Chance::Never
                              : !a.certain.contains(s) ? Chance::Guess
                                                       : Chance::Certain;
        for (size_t n = 0; n < instrs.size(); n++) {
            if (!is_store(instrs[n])) continue;
            std::set<uint16_t> cells;
            for (const Stored& w : writes(effects_of(s, n))) {
                if (is_mem(w.key)) cells.insert(static_cast<uint16_t>(w.key));
            }
            const auto [at, fresh] = stores.try_emplace(instrs[n].loc);
            Store& x = at->second;
            if (fresh) x.cells = cells;
            x.same = x.same && !cells.empty() && x.cells == cells;
            x.chance = std::min(x.chance, chance);
        }
    }
    for (const auto& [l, x] : stores) {
        // An address can have been taken to be the only one. The reach says if that is certain.
        const auto lead = leads.find(l);
        if (!x.same || (lead != leads.end() && !lead->second.only())) continue;
        for (const uint16_t cell : x.cells) globals[cell].emplace(x.chance, l);
    }
}

/// Which numbers that are loaded into a pair of registers are the address of a cell with a name.
/// The same number can also be a distance or a size, so that depends on what it is used for.
void Report::find_addresses() {
    for (const ScopeId s : live) {
        const auto& instrs = a.sc[s].instrs;
        for (size_t n = 0; n < instrs.size(); n++) {
            const auto [at, number] = std::pair(instrs[n].loc, instrs[n].imm);
            if (!pair_loaded(instrs[n]) || address_name(number).empty() || addresses.contains({at, number})) continue;
            // If it does not take a guess to get there, one is no reason to call the number an address.
            const auto& all = copies_of(at);
            const auto certain = [&](const auto& x) { return a.certain.contains(std::get<1>(x)); };
            if (!a.certain.contains(s) && std::any_of(all.begin(), all.end(), certain)) continue;
            if (is_address(s, n)) addresses.emplace(at, number);
        }
    }
}

/// Whether a number that an instruction loads into a pair of registers is used as an address,
/// unchanged. Follow both halves of it along the paths, also through other registers, `push` and
/// `pop`, and into routines.
bool Report::is_address(ScopeId s, size_t n) const {
    struct Way {
        ScopeId scope;
        size_t from;
        Trail trail;
    };
    std::vector<Way> todo{{s, n + 1, Trail::start(*pair_loaded(a.sc[s].instrs[n]))}};
    std::set<std::pair<ScopeId, Trail>> seen;
    const bool certain = a.certain.contains(s), runs = !a.never_run.contains(s);
    const auto go = [&](ScopeId to, const Trail& trail) {
        if (trail.is_lost() || !first_effect.contains(to)) return;
        if ((certain && !a.certain.contains(to)) || (runs && a.never_run.contains(to))) return;
        if (seen.emplace(to, trail).second) todo.push_back({to, 0, trail});
    };
    // The routines that an instruction calls, if any, get what is in the registers. It is still
    // there afterwards if none of them changes it.
    const auto enter = [&](const Scope& sc, const Instr& i, const Trail& trail) {
        for (const SiteId x : sc.sites) {
            if (a.sites[x].loc != i.loc) continue;
            for (const FuncId g : a.sites[x].callees) go(a.f[g].first(), {trail.in, {}});
        }
    };
    const auto come_back = [&](const Scope& sc, const Instr& i, Trail& trail) {
        bool comes_back = false;
        for (const SiteId x : sc.sites) {
            if (a.sites[x].loc != i.loc) continue;
            for (const FuncId g : a.sites[x].callees) {
                const auto& after = a.f[g].summary;
                if (!after) continue;
                comes_back = true;
                for (Key r = 0; r < trail.in.size(); r++) {
                    const Node held = a.ar.node(after->r[r]);
                    const bool untouched = held.op == Op::In && held.a == g && held.b == r;
                    if (!untouched || a.open_ends.contains(g)) trail.in[r] = Trail::OTHER;
                }
            }
        }
        if (!comes_back) trail = {};
    };
    while (!todo.empty()) {
        Way way = std::move(todo.back());
        todo.pop_back();
        const Scope& sc = a.sc[way.scope];
        Trail& trail = way.trail;
        for (size_t i = way.from; i < sc.instrs.size(); i++) {
            const Instr& x = sc.instrs[i];
            if (const auto pair = pair_used(x); pair && trail.is_in(*pair)) return true;
            if (x.flow().kind == Flow::Next) {
                trail.pass(x);
                continue;
            }
            enter(sc, x, trail);
            // Only a call can have something behind it in the same scope.
            if (i + 1 < sc.instrs.size()) come_back(sc, x, trail);
        }
        for (const Edge& e : sc.succ) {
            if ((e.dead && !sc.dead) || a.sc[e.to].loc == EXIT) continue;
            Trail next = trail;
            const Flow::Kind kind = sc.instrs.empty() ? Flow::Next : sc.instrs.back().flow().kind;
            const bool call = kind == Flow::Call || kind == Flow::CallIf;
            // Another scope can start right behind a call. Behind one with a condition, that is
            // also the way without it, and nothing has happened.
            if (e.kind == EdgeKind::AfterCall || (e.kind == EdgeKind::Fall && kind == Flow::Call)) {
                come_back(sc, sc.instrs.back(), next);
                // A jump whose return address was pushed by hand: it is gone now.
                if (!call) next.saved.clear();
            } else if (e.kind != EdgeKind::Fall && call) {
                next.push(Trail::OTHER, Trail::OTHER);
            } else if (e.kind != EdgeKind::Fall && (kind == Flow::Ret || kind == Flow::RetIf || kind == Flow::Reti)) {
                next.pop();
            }
            go(e.to, next);
        }
    }
    return false;
}

/// The name of the cell at an address, or nothing if it has none.
std::string Report::address_name(uint16_t at) const {
    // As in hardware.inc. Without the letter, some of them mean something else to RGBDS.
    if (const char* name = hardware(at)) return std::string("r") + name;
    return globals.contains(at) ? std::format("g_{:04X}", at) : "";
}

/// Replace addresses in a finished text by names, wherever they stand for a cell: `[$C0A0]`, the
/// same with a bank as in `[2:$D000]`, `[LCDC]`, and `at $C0A0` if that is the only one. Numbers
/// in ranges and sums stay. Notes the addresses whose names were used.
std::string Report::with_names(std::string_view text, std::set<uint16_t>& used) const {
    std::string out;
    out.reserve(text.size() + text.size() / 32);
    size_t done = 0;
    const auto replace = [&](size_t from, size_t to, uint16_t cell) {
        const std::string name = address_name(cell);
        if (name.empty()) return;
        out += text.substr(done, from - done);
        out += name;
        done = to;
        used.insert(cell);
    };
    for (size_t i = text.find_first_of("[$"); i != std::string_view::npos; i = text.find_first_of("[$", i + 1)) {
        if (text[i] == '$') {
            const bool alone = i + 5 >= text.size() || text[i + 5] == ',' || text[i + 5] == '\n';
            if (!alone || i < 4 || text.substr(i - 4, 4) != " at ") continue;
            if (const auto cell = address_at(text, i)) replace(i, i + 5, *cell);
            continue;
        }
        size_t from = i + 1;
        if (from + 1 < text.size() && (is_digit(text[from]) || text[from] == '?') && text[from + 1] == ':') from += 2;
        if (const auto cell = address_at(text, from)) {
            if (from + 5 < text.size() && text[from + 5] == ']') replace(from, from + 5, *cell);
            continue;
        }
        constexpr size_t LONGEST = 5;
        const std::string_view near = text.substr(from, LONGEST + 1);
        const size_t size = near.find_first_of("]-");
        if (size == std::string_view::npos) continue;
        const auto known = registers_by_name().find(near.substr(0, size));
        if (known != registers_by_name().end()) replace(from, from + size, known->second);
    }
    out += text.substr(done);
    return out;
}

/// The text of an instruction with names in it.
std::string Report::with_names(std::string text, const Instr& i, std::set<uint16_t>& used) const {
    if (!addresses.contains({i.loc, i.imm})) return with_names(text, used);
    used.insert(i.imm);
    return text.replace(text.find('$'), 5, address_name(i.imm));
}

/// The definitions of the names, in the syntax of RGBDS, each with the stores that the cell is
/// known by. A hardware register gets a name if it was used, even if nothing is stored there so.
std::string Report::definitions_of_names(const std::set<uint16_t>& used) const {
    constexpr size_t SHOWN = 4;
    constexpr const char* HEADINGS[] = {"Globals, each with instructions that always store to this address",
                                        "Hardware registers"};
    const std::string rule(70, '#');
    std::string out;
    for (const bool registers : {false, true}) {
        std::set<uint16_t> cells;
        for (const uint16_t cell : used) {
            if ((hardware(cell) != nullptr) == registers) cells.insert(cell);
        }
        if (cells.empty()) continue;
        out += std::format("\n; {0}\n; {1}\n; {0}\n\n", rule, HEADINGS[registers ? 1 : 0]);
        for (const uint16_t cell : cells) {
            std::string line = std::format("DEF {} EQU ${:04X}", address_name(cell), cell);
            if (const auto known = globals.find(cell); known != globals.end()) {
                const auto& stores = known->second;
                line = std::format("{:<24} ; stored at", line);
                size_t n = 0;
                for (const auto& [_, at] : stores) {
                    if (n++ < SHOWN) line += " " + show_loc(at);
                }
                if (n > SHOWN) line += std::format(" and {} more", n - SHOWN);
                if (stores.begin()->first == Chance::Guess) line += ", only by code that is a guess";
                if (stores.begin()->first == Chance::Never) line += ", only by code that cannot run";
            }
            out += line + '\n';
        }
    }
    return out;
}

}  // namespace gblanes
