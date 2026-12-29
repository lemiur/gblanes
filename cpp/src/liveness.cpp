#include "liveness.hpp"

#include <algorithm>
#include <bit>
#include <map>
#include <set>

namespace gblanes {
namespace {

constexpr uint32_t bit(uint32_t r) { return 1u << r; }
constexpr uint32_t FLAGS = bit(reg::FZ) | bit(reg::FN) | bit(reg::FH) | bit(reg::FC);
/// Operand field: B C D E H L [HL] A.
constexpr int AT_HL = 6;
constexpr std::array<uint32_t, 8> R8 = {reg::B, reg::C, reg::D, reg::E, reg::H, reg::L, 0, reg::A};
/// BC, DE and HL.
constexpr std::array<uint32_t, 3> HIGH = {reg::B, reg::D, reg::H};
constexpr uint32_t HL = bit(reg::H) | bit(reg::L);

Wiring wire(const Instr& i) {
    Wiring w;
    const auto part = [&](uint32_t to, uint32_t from) { w.parts[w.count++] = {to, from}; };
    constexpr uint32_t A = bit(reg::A), Z = bit(reg::FZ), N = bit(reg::FN), H = bit(reg::FH), C = bit(reg::FC);
    const int y = i.op >> 3 & 7, z = i.op & 7;
    const size_t p = i.op >> 4 & 3;
    // The upper and the lower register of a pair. Nothing is said about SP.
    const uint32_t high = p < 3 ? bit(HIGH[p]) : 0, low = p < 3 ? bit(HIGH[p] + 1) : 0;
    // An operand field as a source and as a destination.
    const auto from = [&](int f) {
        if (f == AT_HL) w.at = Wiring::Hl;
        return f == AT_HL ? Wiring::READ : bit(R8[static_cast<size_t>(f)]);
    };
    const auto to = [&](int f) {
        if (f == AT_HL) w.at = Wiring::Hl;
        return f == AT_HL ? Wiring::STORED : bit(R8[static_cast<size_t>(f)]);
    };
    const Flow flow = i.flow();
    if (flow.kind != Flow::Next) {
        if (flow.conditional()) w.decides = flow.cond == Cond::Nz || flow.cond == Cond::Z ? Z : C;
        switch (flow.kind) {
            case Flow::Call: case Flow::CallIf:
                // The return address is a number.
                w.at = Wiring::Push;
                part(Wiring::STORED | Wiring::STORED_NEXT, 0);
                break;
            case Flow::Ret: case Flow::RetIf: case Flow::Reti:
                w.at = Wiring::Pop;
                w.decides |= Wiring::READ | Wiring::READ_NEXT;
                break;
            case Flow::JumpHl: w.decides = HL; break;
            default: break;
        }
        return w;
    }
    if (i.cb) {
        const uint32_t v = from(z);
        if (i.op >> 6 == 1) {
            part(Z, v);
            part(N | H, 0);
        } else if (i.op >> 6 >= 2) {
            part(to(z), v);
        } else {
            const bool through_carry = y == 2 || y == 3, swap = y == 6;
            part(to(z) | Z, v | (through_carry ? C : 0));
            part(C, swap ? 0 : v);
            part(N | H, 0);
        }
        return w;
    }
    switch (i.op) {
        case 0x00: case 0x10: case 0x76: case 0xF3: case 0xFB: return w;
        case 0x31: case 0x33: case 0x3B: return w;
        case 0x01: case 0x11: case 0x21: part(high | low, 0); return w;
        case 0x02: case 0x12: case 0x0A: case 0x1A:
            w.at = p == 0 ? Wiring::Bc : Wiring::De;
            if (i.op & 8) part(A, Wiring::READ);
            else part(Wiring::STORED, A);
            return w;
        case 0x22: case 0x32: case 0x2A: case 0x3A:
            w.at = Wiring::Hl;
            if (i.op & 8) part(A, Wiring::READ);
            else part(Wiring::STORED, A);
            part(bit(reg::H), HL);
            part(bit(reg::L), bit(reg::L));
            return w;
        case 0x03: case 0x13: case 0x23: case 0x0B: case 0x1B: case 0x2B:
            part(high, high | low);
            part(low, low);
            return w;
        case 0x08:
            w.at = Wiring::Operand;
            part(Wiring::STORED | Wiring::STORED_NEXT, 0);
            return w;
        case 0x29:
            // Twice as much carries what was the highest bit, whatever L is.
            part(bit(reg::H), HL);
            part(bit(reg::L), bit(reg::L));
            part(H | C, bit(reg::H));
            part(N, 0);
            return w;
        case 0x09: case 0x19: case 0x39:
            part(bit(reg::H) | H | C, HL | high | low);
            part(bit(reg::L), bit(reg::L) | low);
            part(N, 0);
            return w;
        case 0x07: case 0x0F: case 0x17: case 0x1F:
            part(A, A | (y >= 2 ? C : 0));
            part(C, A);
            part(Z | N | H, 0);
            return w;
        case 0x27:
            part(A | Z, A | N | H | C);
            part(C, A | N | C);
            part(H, 0);
            return w;
        case 0x2F:
            part(A, A);
            part(N | H, 0);
            return w;
        case 0x37: part(C | N | H, 0); return w;
        case 0x3F:
            part(C, C);
            part(N | H, 0);
            return w;
        case 0xC1: case 0xD1: case 0xE1: case 0xF1:
            w.at = Wiring::Pop;
            part(p == 3 ? A : high, Wiring::READ_NEXT);
            part(p == 3 ? FLAGS : low, Wiring::READ);
            return w;
        case 0xC5: case 0xD5: case 0xE5: case 0xF5:
            w.at = Wiring::Push;
            part(Wiring::STORED_NEXT, p == 3 ? A : high);
            part(Wiring::STORED, p == 3 ? FLAGS : low);
            return w;
        case 0xE0: case 0xE2: case 0xEA: case 0xF0: case 0xF2: case 0xFA:
            w.at = z == 0 ? Wiring::HighOperand : i.op & 8 ? Wiring::Operand : Wiring::HighC;
            if (i.op < 0xF0) part(Wiring::STORED, A);
            else part(A, Wiring::READ);
            return w;
        case 0xE8: part(FLAGS, 0); return w;
        case 0xF8: part(FLAGS | HL, 0); return w;
        case 0xF9: w.decides = HL; return w;
        default: break;
    }
    if (i.op < 0x40 && z == 6) {
        part(to(y), 0);
    } else if (i.op < 0x40) {
        const uint32_t v = from(y);
        part(to(y) | Z | H, v);
        part(N, 0);
    } else if (i.op < 0x80) {
        const uint32_t v = from(z);
        part(to(y), v);
    } else {
        const bool itself = i.op < 0xC0 && z == 7;
        const uint32_t v = i.op < 0xC0 ? from(z) : 0;
        switch (y) {
            case 0: case 1:
                part(A | Z, A | v | (y == 1 ? C : 0));
                part(H | C, A | v | (y == 1 && !itself ? C : 0));
                part(N, 0);
                break;
            case 2: case 3: case 7:
                // What is left of A - A is only the carry.
                part(Z | H | C | (y == 7 ? 0 : A), (itself ? 0 : A | v) | (y == 3 ? C : 0));
                part(N, 0);
                break;
            default:
                part(A | Z, y == 5 && itself ? 0 : A | v);
                part(N | H | C, 0);
                break;
        }
    }
    return w;
}

}  // namespace

bool Wiring::uses(uint32_t bits, bool from) const {
    if (from && (decides & bits) != 0) return true;
    return std::any_of(parts.begin(), parts.begin() + count, [&](const Part& x) { return ((from ? x.from : x.to) & bits) != 0; });
}

const Wiring& wiring_of(const Instr& i) {
    static const std::vector<Wiring> all = [] {
        std::vector<Wiring> out;
        for (uint32_t n = 0; n < 512; n++) {
            Instr x;
            x.op = static_cast<uint8_t>(n);
            x.cb = n > 0xFF;
            out.push_back(wire(x));
        }
        return out;
    }();
    return all[i.op + (i.cb ? 256u : 0u)];
}

namespace {

/// Under which condition something matters at a place in a routine, as a sum of these: if a register
/// or flag matters after the routine returns (one bit for each), if the very same thing does, or in
/// any case.
using Mask = uint16_t;
constexpr uint32_t REGISTERS = reg::FC + 1;
constexpr Mask SAME = 1u << REGISTERS, ALWAYS = SAME << 1;

/// The things that can matter. First the registers and flags, then what is on the stack anywhere, then
/// the bytes of the routine's own part of the stack, then cells: neighbors that nothing in the
/// program tells apart are one of them.
constexpr uint32_t STACK = REGISTERS;
constexpr uint32_t SLOTS = STACK + 1;
/// Bytes on the stack are counted from where the return address of the routine is. Beyond these,
/// they are not told apart.
constexpr int LOWEST = -96, HIGHEST = 32;
constexpr uint32_t CELLS = SLOTS + (HIGHEST - LOWEST);
constexpr bool has_slot(int n) { return n >= LOWEST && n < HIGHEST; }
constexpr uint32_t slot(int n) { return static_cast<uint32_t>(static_cast<int>(SLOTS) + n - LOWEST); }

/// Work RAM and high RAM have a number for each byte. The upper half of work RAM has seven banks.
constexpr uint32_t PAGE = 0x1000, WORK_BANKS = 7, HIGH_RAM = PAGE * (1 + WORK_BANKS), BYTES = HIGH_RAM + 0x7F;
constexpr uint16_t FF46 = 0xFF46, FF55 = 0xFF55;

/// Whether an address is one of those. `first_address` has been asked before.
constexpr bool is_tracked(uint16_t at) { return (at >= 0xC000 && at < 0xE000) || (at >= 0xFF80 && at != 0xFFFF); }

/// A run of bytes, or of facts.
using Span = std::pair<uint32_t, uint32_t>;

/// The bytes at address `at`. `bank` is the one from the key of the cell; if it does not say which
/// one, or the banks are not told apart, these are several.
void add_bytes(std::vector<Span>& to, uint16_t first, uint16_t last, std::optional<uint8_t> bank, bool banked) {
    const auto add = [&](uint32_t base, uint32_t from, uint32_t until, uint32_t start) {
        const uint32_t x = std::max<uint32_t>(first, from), y = std::min<uint32_t>(last, until);
        if (x <= y) to.emplace_back(base + x - start, base + y - start);
    };
    add(0, 0xC000, 0xCFFF, 0xC000);
    for (uint32_t b = 1; b <= WORK_BANKS; b++) {
        if (banked ? !bank || *bank == b : b == 1) add(b * PAGE, 0xD000, 0xDFFF, 0xD000);
    }
    add(HIGH_RAM, 0xFF80, 0xFFFE, 0xFF80);
}

/// The bank in the key of a cell in work RAM, if it is known.
std::optional<uint8_t> bank_in(Key k) {
    const uint32_t bank = k >> 16 & 0xFF;
    return bank >= 1 && bank <= WORK_BANKS ? std::optional(static_cast<uint8_t>(bank)) : std::nullopt;
}

}  // namespace

struct Liveness::Work {
    Liveness& out;
    Analyzer& a;
    Arena& ar;
    const bool banked;

    /// Memory that an instruction uses.
    struct Place {
        /// `Elsewhere` is memory whose content always matters, or a read from there. `Loose` is on the
        /// stack, but nobody knows where.
        enum Kind : uint8_t { Elsewhere, Cells, Slot, Loose, Anywhere };
        Kind kind = Elsewhere;
        /// It is exactly one byte, so what was there before is gone after a store.
        bool one = false;
        /// `push`, `pop` or a call uses it. Then it is on the stack that code uses there.
        bool pushed = false;
        /// It can also be memory whose content always matters.
        bool more = false;
        int slot = 0;
        /// First bytes, later facts.
        std::vector<Span> cells;
        auto operator<=>(const Place&) const = default;
    };
    std::vector<Place> places;
    std::map<Place, uint32_t> place_ids;
    /// By place: whether it can be on a stack, and whether it can be somewhere else as well.
    std::vector<uint8_t> on_stack, also_elsewhere;

    /// Where the stack pointer is: at a distance from the start of the routine, at an address, at
    /// an unknown distance, or it was loaded from somewhere.
    struct Pointed {
        enum Kind : uint8_t { Relative, Fixed, Unknown, Lost };
        Kind kind = Unknown;
        int at = 0;
        bool operator==(const Pointed&) const = default;
    };
    struct Call {
        std::vector<FuncId> to;
        Pointed sp;
        /// The routines are entered with interrupts off, on, or as the caller was.
        enum Ime : uint8_t { Off, On, Same } ime;
    };
    static constexpr uint32_t NOWHERE = UINT32_MAX;
    struct Step {
        const Wiring* wiring;
        /// The bytes that it reads or stores, and what else is read then.
        uint32_t low = NOWHERE, high = NOWHERE, code = NOWHERE, copied = NOWHERE;
        /// The calls it makes and comes back from: the first one in `calls`, and how many.
        uint32_t call = 0;
        uint16_t count = 0;
        /// Interrupts that can arrive before it, and whether that depends on the caller.
        uint8_t who = 0;
        bool as_called = false;
        /// Something that is not known can run after it, and whether that can be another task.
        bool open = false, switched = false;
        /// Where the stack pointer is before it.
        Pointed sp;
    };
    /// A scope, and where control goes at its end.
    struct Body {
        ScopeId scope;
        std::vector<Step> steps;
        /// Ways past the instruction with a condition, ways that it takes itself, and ways that lead
        /// through the routines which it calls.
        std::vector<uint32_t> past, direct, through;
        /// Anything can come after it.
        bool open = false;
        /// The routines that are called at the end return, but it is not known where to.
        bool lost = false;
    };
    static constexpr uint32_t EXIT_WAY = UINT32_MAX;
    std::vector<Call> calls;
    struct Routine {
        std::vector<Body> bodies;
        /// Who comes before each of them.
        std::vector<std::vector<uint32_t>> before;
        uint32_t first = 0;
        std::vector<FuncId> callers;
        /// The handlers that can interrupt it.
        uint8_t who = 0;
        bool reached = false;
        /// Ways out of inlined routines: the routine, and where they lead.
        std::vector<std::pair<FuncId, uint32_t>> left;
    };
    std::vector<Routine> routines;
    std::vector<FuncId> order;
    std::array<std::optional<FuncId>, 5> handlers;

    uint32_t count = 0;
    /// Bytes that always matter: the stack, and what is copied while the program goes on.
    std::vector<uint8_t> pinned;
    std::vector<uint8_t> fixed;
    /// Those of them that can be on a stack.
    std::vector<uint8_t> stacked;
    /// A stack can be where every store matters.
    bool loud_stack = false;
    /// By routine: when each fact matters at its start.
    std::vector<std::vector<Mask>> made_of;
    /// What matters after an inlined routine, and after other code that has the same start.
    std::vector<std::vector<uint8_t>> left;
    std::vector<std::set<FuncId>> alike;

    Work(Liveness& result, Analyzer& analyzer)
        : out(result), a(analyzer), ar(analyzer.ar), banked(analyzer.leads.banks.work != 0), routines(a.f.size()),
          pinned(BYTES, 0), made_of(a.f.size()), left(a.f.size()), alike(a.f.size()) {}

    // ----- Reading the program -----

    uint32_t id_of(Place x) {
        const auto [at, fresh] = place_ids.emplace(std::move(x), static_cast<uint32_t>(places.size()));
        if (fresh) places.push_back(at->first);
        return at->second;
    }

    Pointed stack(FuncId f, E sp) {
        const auto [base, off] = ar.base_offset(sp);
        if (!base) return {Pointed::Fixed, off};
        if (!ar.is_stack_addr(*base)) return {Pointed::Lost, 0};
        const Node n = ar.node(*base);
        if (n.op != Op::In || n.a != f) return {Pointed::Unknown, 0};
        return {Pointed::Relative, static_cast<int16_t>(off)};
    }

    /// The byte at a known address.
    uint32_t byte_at(const State& st, uint16_t at, bool pushed) {
        at = a.rom->first_address(at);
        Place x;
        x.pushed = pushed;
        x.more = true;
        if (is_tracked(at)) {
            x.more = false;
            x.kind = Place::Cells;
            const auto bank = banked && at >= 0xD000 && at < 0xE000 ? bank_in(a.cell_in(st, at)) : std::nullopt;
            add_bytes(x.cells, at, at, bank, banked);
            x.one = x.cells.size() == 1;
        }
        return id_of(std::move(x));
    }

    /// Anything at these addresses.
    uint32_t bytes_in(const Ranges& reach) {
        Place x;
        x.kind = Place::Cells;
        for (const auto& r : reach.runs()) {
            add_bytes(x.cells, r.first, r.last, std::nullopt, banked);
            const uint32_t first = std::max<uint32_t>(r.first, 0xE000), last = std::min<uint32_t>(r.last, 0xFDFF);
            if (first <= last) {
                add_bytes(x.cells, static_cast<uint16_t>(first - Rom::ECHO), static_cast<uint16_t>(last - Rom::ECHO), std::nullopt, banked);
            }
        }
        // These areas are work RAM, its copy and high RAM, and `$FFFF` is a register. What is only an
        // estimate can be anywhere else.
        constexpr uint16_t RAM = 1u << 4 | 1u << 5 | 1u << 9;
        x.more = (reach.areas() & ~RAM) != 0 || reach.contains(0xFFFF) || !reach.certain();
        sort_unique(x.cells);
        return id_of(std::move(x));
    }

    uint32_t anywhere() {
        Place x;
        x.kind = Place::Anywhere;
        return id_of(std::move(x));
    }

    uint32_t place(ScopeId s, const State& st, E addr, bool pushed) {
        const Pointed on = stack(a.sc[s].func, addr);
        Place x;
        x.pushed = pushed;
        if (on.kind == Pointed::Unknown || (on.kind == Pointed::Relative && !has_slot(on.at))) {
            x.kind = Place::Loose;
            return id_of(std::move(x));
        }
        if (on.kind == Pointed::Relative) {
            x.kind = Place::Slot;
            x.slot = on.at;
            x.one = true;
            return id_of(std::move(x));
        }
        auto known = ar.as_const(addr);
        const Pointer* p = known ? nullptr : a.pointers.get({s, addr});
        if (p) known = p->only;
        if (known) return byte_at(st, *known, pushed);
        // What is there can be known without the address, because the code has stored it there.
        const Ranges* reach = p && !p->reach.empty() ? &p->reach : out.reaches.get(addr);
        if (!reach || reach->empty() || reach->size() == 0x10000) return anywhere();
        return bytes_in(*reach);
    }

    /// The numbers that a register can hold, as far as it only comes from the callers.
    std::optional<std::set<uint16_t>> numbers(E v, int depth) {
        v = ar.eval(v);
        if (const auto n = ar.as_const(v)) return std::set<uint16_t>{*n};
        const Node n = ar.node(v);
        if (depth == 0 || n.b >= reg::SP) return std::nullopt;
        std::vector<E> from;
        if (n.op == Op::In && a.f[n.a].kind.tag == Kind::Routine) {
            for (const SiteId x : a.f[n.a].callers) from.push_back(a.sites[x].state.r[n.b]);
        } else if (n.op == Op::Phi) {
            for (const Edge* e : a.arrivals(n.a)) from.push_back(e->state.r[n.b]);
            if (a.at_entry(a.sc[n.a])) from.push_back(a.f[a.sc[n.a].func].init.r[n.b]);
        }
        if (from.empty()) return std::nullopt;
        std::set<uint16_t> all;
        for (const E x : from) {
            const auto some = numbers(x, depth - 1);
            if (!some) return std::nullopt;
            all.insert(some->begin(), some->end());
        }
        return all;
    }

    /// What the hardware can copy to the sprite table if it is not known from where. High RAM is not
    /// among it: the highest addresses are those of work RAM, too.
    uint32_t any_page() {
        Ranges all;
        all.add(0x0000, 0xDFFF);
        return bytes_in(all);
    }

    /// What the hardware copies when `v` is stored in `DMA`: 160 bytes to the sprite table.
    uint32_t sprites_from(E v) {
        const auto pages = numbers(v, 4);
        if (!pages) return any_page();
        Ranges all;
        for (const uint16_t page : *pages) {
            const uint16_t first = static_cast<uint16_t>((page >= 0xE0 ? page - 0x20 : page) << 8);
            all.merge([&] {
                Ranges r;
                r.add(first, static_cast<uint16_t>(first + 0x9F));
                return r;
            }());
        }
        return bytes_in(all);
    }

    /// A Color copies to video memory while the program goes on, so what is read then always matters.
    void pin_copied(const State& st, FuncId f, E size) {
        const auto held = [&](uint16_t at) { return ar.number(st.get(ar, a.origin(f), a.opt.cgb, a.leads, mem_key(0, at))); };
        const auto high = held(0xFF51), low = held(0xFF52), length = ar.number(size);
        uint32_t first = 0, last = 0xFFFF;
        if (high && low) {
            first = static_cast<uint32_t>(*high << 8 | (*low & 0xF0));
            last = std::min<uint32_t>(first + ((length.value_or(0x7F) & 0x7F) + 1) * 16 - 1, 0xFFFF);
        }
        std::vector<Span> bytes;
        add_bytes(bytes, static_cast<uint16_t>(first), static_cast<uint16_t>(last), std::nullopt, banked);
        for (const auto& [x, y] : bytes) std::fill(pinned.begin() + x, pinned.begin() + y + 1, uint8_t{1});
    }

    Call::Ime ime_of(FuncId f, E ime) const {
        const Node n = ar.node(ime);
        if (n.op == Op::Const) return n.a == 0 ? Call::Off : Call::On;
        return n.op == Op::In && n.a == f ? Call::Same : Call::On;
    }

    void add_calls(const Scope& x, Loc at, Step& step) {
        step.call = static_cast<uint32_t>(calls.size());
        for (const SiteId id : x.sites) {
            const Site& site = a.sites[id];
            if (site.loc != at || site.callees.empty()) continue;
            calls.push_back({site.callees, stack(x.func, site.state.r[reg::SP]), ime_of(x.func, site.state.r[reg::IME])});
            step.count++;
        }
    }

    Body read(ScopeId s, const FxMap<ScopeId, uint32_t>& index) {
        const Scope& x = a.sc[s];
        Body b;
        b.scope = s;
        State st = a.start_of(s);
        // Jumps of which not all targets are known.
        std::vector<Loc> open, switched;
        for (const JumpId id : x.jumps) {
            const Jump& j = a.jumps[id];
            // Other tasks run before a switched stack is this one again.
            if ((!j.complete && !ar.as_const(j.dest)) || j.switched) open.push_back(j.loc);
            if (j.switched) switched.push_back(j.loc);
        }
        bool calls_at_end = false;
        for (size_t n = 0; n < x.instrs.size(); n++) {
            const Instr& i = x.instrs[n];
            const Flow flow = i.flow();
            const auto here = [n](const auto& y) { return y.first == n; };
            const auto computed = std::find_if(x.computed.begin(), x.computed.end(), here);
            Log log;
            Env env = a.env(x.func, s, i.loc, log);
            if (computed != x.computed.end()) env.operand = computed->second;
            Step step;
            step.wiring = &wiring_of(i);
            step.who = st.arriving(env);
            step.as_called = ar.node(st.r[reg::IME]).op == Op::In;
            step.sp = stack(x.func, st.r[reg::SP]);
            step.open = std::erase(open, i.loc) > 0 || a.doubtful_returns.contains({s, i.loc});
            step.switched = contains(switched, i.loc);
            if (i.addr() >= 0x8000) {
                // Running it reads it.
                Ranges bytes;
                bytes.add(i.addr(), static_cast<uint16_t>(i.addr() + i.len - 1));
                step.code = bytes_in(bytes);
            }
            if (const auto addr = address(*step.wiring, st, env, i)) {
                const bool pushed = step.wiring->at == Wiring::Push || step.wiring->at == Wiring::Pop;
                step.low = place(s, st, *addr, pushed);
                constexpr uint32_t TWO = Wiring::READ_NEXT | Wiring::STORED_NEXT;
                uint32_t used = step.wiring->decides;
                for (uint8_t k = 0; k < step.wiring->count; k++) used |= step.wiring->parts[k].to | step.wiring->parts[k].from;
                if ((used & TWO) != 0) {
                    const E one = ar.k(1);
                    const E next = ar.eval(ar.make(Op::Add16, *addr, one));
                    step.high = place(s, st, next, pushed);
                }
                if (step.wiring->stores()) {
                    const Ranges* reach = nullptr;
                    if (const Pointer* p = ar.as_const(*addr) ? nullptr : a.pointers.get({s, *addr}); p && !p->only) reach = &p->reach;
                    const bool anywhere_else = places[step.low].kind == Place::Anywhere;
                    if (anywhere_else || (reach && reach->contains(FF46))) step.copied = any_page();
                    if (a.opt.cgb && (anywhere_else || (reach && reach->contains(FF55)))) std::fill(pinned.begin(), pinned.end(), uint8_t{1});
                }
            }
            if (flow.kind == Flow::Next) {
                st.exec(env, i);
                if (is_banked(i.loc) && !st.bank(ar)) st.set_bank(ar, bank_of(i.loc));
                for (const auto& [k, v] : log.writes) {
                    if (k == mem_key(0, FF46)) step.copied = sprites_from(v);
                    if (k == mem_key(0, FF55) && a.opt.cgb) pin_copied(st, x.func, v);
                }
            } else {
                add_calls(x, i.loc, step);
                const auto back_at = std::find_if(x.after_call.begin(), x.after_call.end(), here);
                if (back_at != x.after_call.end()) {
                    st = back_at->second;
                    if (step.count == 0) step.open = true;
                } else {
                    calls_at_end = step.count > 0;
                }
            }
            b.steps.push_back(step);
        }
        find_ways(b, x, calls_at_end, index);
        b.open = b.open || !open.empty();
        return b;
    }

    /// The address that an instruction uses: that of the lower byte, if there are two.
    std::optional<E> address(const Wiring& w, const State& st, const Env& env, const Instr& i) {
        const auto operand = [&] { return env.operand ? *env.operand : ar.k(i.imm); };
        const auto in_page = [&](E low) {
            const E page = ar.k(0xFF);
            return ar.eval(ar.make(Op::Concat, page, low));
        };
        switch (w.at) {
            case Wiring::Nowhere: return std::nullopt;
            case Wiring::Bc: return ar.eval(st.pair(ar, 0));
            case Wiring::De: return ar.eval(st.pair(ar, 1));
            case Wiring::Hl: return ar.eval(st.pair(ar, 2));
            case Wiring::HighC: return in_page(ar.eval(st.r[reg::C]));
            case Wiring::HighOperand: return in_page(operand());
            case Wiring::Operand: return ar.eval(operand());
            case Wiring::Pop: return st.r[reg::SP];
            case Wiring::Push: {
                const E two = ar.k(0xFFFE);
                return ar.eval(ar.make(Op::Add16, st.r[reg::SP], two));
            }
        }
        return std::nullopt;
    }

    /// Where control goes at the end of a scope.
    void find_ways(Body& b, const Scope& x, bool has_calls, const FxMap<ScopeId, uint32_t>& index) {
        const Instr* last = x.instrs.empty() ? nullptr : &x.instrs.back();
        const Flow flow = last ? last->flow() : Flow{};
        bool any = false, through = false;
        for (const Edge& e : x.succ) {
            const Scope& to = a.sc[e.to];
            // What an instruction with a condition does if that is not met.
            const bool past = flow.conditional() && e.kind == EdgeKind::Fall;
            any = any || !past;
            bool direct = true, by_call = false;
            if (has_calls && !past) {
                const bool plain = e.kind == EdgeKind::Taken || e.kind == EdgeKind::Indirect || e.kind == EdgeKind::Call;
                switch (flow.kind) {
                    case Flow::Call: case Flow::CallIf:
                        by_call = !plain;
                        direct = e.kind != EdgeKind::AfterCall;
                        break;
                    case Flow::Jump:
                        by_call = !plain;
                        direct = plain || (e.kind == EdgeKind::Jump && addr_of(to.loc) == flow.to);
                        break;
                    case Flow::JumpIf: case Flow::JumpHl:
                        by_call = !plain;
                        direct = plain;
                        break;
                    // A `ret` can return, or go to a routine that returns to the same place.
                    default: by_call = !plain; break;
                }
            }
            through = through || by_call;
            if (a.never_run.contains(e.to)) continue;
            const uint32_t* known = index.get(e.to);
            if (!known && to.loc != EXIT) {
                b.open = true;
                continue;
            }
            const uint32_t way = to.loc == EXIT ? EXIT_WAY : *known;
            if (past) b.past.push_back(way);
            if (!past && direct) b.direct.push_back(way);
            if (by_call) b.through.push_back(way);
        }
        const bool returns = has_calls && [&] {
            const Step& step = b.steps.back();
            for (uint32_t n = step.call; n < step.call + step.count; n++) {
                for (const FuncId g : calls[n].to) {
                    if (a.f[g].summary) return true;
                }
            }
            return false;
        }();
        // The program starts over there, or goes on somewhere with a stack of its own.
        b.lost = returns && !through;
        const bool leaves = last && flow.kind != Flow::Next && !(flow.kind == Flow::Illegal);
        if (!any && !has_calls && (leaves || !last || flow.kind == Flow::Next)) b.open = true;
        switch (x.end.tag) {
            case End::Unresolved: case End::GaveUp: case End::NoCode: case End::Unbalanced: b.open = true; break;
            default: break;
        }
        if (x.end.partly || (x.returns && !a.all_returns_known(*x.returns, x.func))) b.open = true;
        // The scope goes on elsewhere after a call that has come back.
        if (!has_calls && !b.steps.empty() && b.steps.back().count > 0) std::swap(b.direct, b.through);
        sort_unique(b.past);
        sort_unique(b.direct);
        sort_unique(b.through);
    }

    void read_program() {
        for (const auto& [at, p] : a.pointers) {
            if (p.reach.empty()) continue;
            Ranges& all = out.reaches[at.second];
            if (all.empty()) all = p.reach;
            else all.merge(p.reach);
        }
        // Everything that control can come to, from the start of the program and the handlers.
        std::vector<ScopeId> queue;
        FxSet<ScopeId> seen;
        for (FuncId f = 0; f < a.f.size(); f++) {
            const Func& x = a.f[f];
            if (x.retired || x.kind.tag == Kind::Routine) continue;
            if (x.kind.tag == Kind::Interrupt) handlers[x.kind.n] = f;
            queue.push_back(x.first());
        }
        std::vector<std::vector<ScopeId>> found(a.f.size());
        while (!queue.empty()) {
            const ScopeId s = queue.back();
            queue.pop_back();
            const Scope& x = a.sc[s];
            if (!x.entry || x.loc == EXIT || a.never_run.contains(s) || !seen.insert(s)) continue;
            found[x.func].push_back(s);
            for (const Edge& e : x.succ) queue.push_back(e.to);
            for (const SiteId site : x.sites) {
                for (const FuncId g : a.sites[site].callees) queue.push_back(a.f[g].first());
            }
        }
        for (FuncId f = 0; f < a.f.size(); f++) {
            auto& scopes = found[f];
            Routine& r = routines[f];
            if (scopes.empty()) continue;
            // What comes later in the routine comes first here.
            std::sort(scopes.begin(), scopes.end(), [&](ScopeId x, ScopeId y) {
                return std::pair(a.sc[x].order, x) > std::pair(a.sc[y].order, y);
            });
            FxMap<ScopeId, uint32_t> index;
            for (uint32_t n = 0; n < scopes.size(); n++) index.insert(scopes[n], n);
            r.reached = index.contains(a.f[f].first());
            if (!r.reached) continue;
            r.first = *index.get(a.f[f].first());
            r.before.resize(scopes.size());
            for (const ScopeId s : scopes) r.bodies.push_back(read(s, index));
            for (uint32_t n = 0; n < r.bodies.size(); n++) {
                const Body& b = r.bodies[n];
                for (const auto* ways : {&b.past, &b.direct, &b.through}) {
                    for (const uint32_t to : *ways) {
                        if (to != EXIT_WAY && !contains(r.before[to], n)) r.before[to].push_back(n);
                        note_left(r, a.sc[b.scope].ctx, to);
                    }
                }
                for (const Step& step : b.steps) {
                    r.who |= step.who;
                    for (uint32_t c = step.call; c < step.call + step.count; c++) {
                        for (const FuncId g : calls[c].to) routines[g].callers.push_back(f);
                    }
                }
                note_alike(f, b.scope);
            }
            sort_unique(r.left);
            order.push_back(f);
        }
        for (Routine& r : routines) sort_unique(r.callers);
        std::sort(order.begin(), order.end(), [&](FuncId x, FuncId y) { return std::pair(a.f[x].rank, x) < std::pair(a.f[y].rank, y); });
    }

    /// Note which routines that are walked inside this one end on a way.
    void note_left(Routine& r, Ctx from, uint32_t to) const {
        const Ctx until = to == EXIT_WAY ? 0 : a.sc[r.bodies[to].scope].ctx;
        std::vector<FuncId> ended;
        Ctx c = from;
        for (; c != 0 && c != until; c = a.frames[c].parent) ended.push_back(a.frames[c].func);
        // Otherwise it goes into another one.
        if (c != until) return;
        for (const FuncId f : ended) r.left.emplace_back(f, to);
    }

    /// The listing has one header for a routine. If other code runs into it, or jumps there without a
    /// call, what matters after that code counts as well.
    void note_alike(FuncId f, ScopeId s) {
        const Ctx ctx = a.sc[s].ctx;
        const FuncId in = ctx != 0 ? a.frames[ctx].func : f;
        for (const Instr& i : a.sc[s].instrs) {
            const FuncId* g = a.by_entry.get(i.loc);
            if (g && *g != in) alike[*g].insert(in);
        }
    }

    // ----- The stack -----

    /// Which handlers can run while handler `h` does, unless something is not known about that.
    uint8_t nested(FuncId h) const {
        uint8_t all = 0;
        std::set<std::pair<FuncId, bool>> seen;
        std::vector<std::pair<FuncId, bool>> queue{{h, false}};
        while (!queue.empty()) {
            const auto [f, on] = queue.back();
            queue.pop_back();
            if (!seen.emplace(f, on).second) continue;
            for (const Body& b : routines[f].bodies) {
                for (const Step& step : b.steps) {
                    if (!step.as_called || on) all |= step.who;
                    for (uint32_t c = step.call; c < step.call + step.count; c++) {
                        const bool then = calls[c].ime == Call::On || (calls[c].ime == Call::Same && on);
                        for (const FuncId g : calls[c].to) queue.emplace_back(g, then);
                    }
                }
            }
        }
        return all;
    }

    /// Find the bytes that can be on a stack: from each address that the stack pointer is set to, as
    /// far down as the routines and handlers can use it. If a routine can call itself, or a handler
    /// interrupt itself, nothing says how far that is. Then it is taken for granted that it ends before
    /// the next cell that the program uses for something else.
    std::vector<uint8_t> find_stacks() {
        constexpr int ENDLESS = 0x2000;
        std::vector<int> depth(a.f.size(), 0);
        bool vague = false, loaded = false, lost = false;
        for (const FuncId f : order) {
            for (const Body& b : routines[f].bodies) {
                for (const Step& step : b.steps) {
                    const bool push = step.wiring->at == Wiring::Push;
                    if (step.sp.kind == Pointed::Relative) {
                        depth[f] = std::max(depth[f], (push ? 2 : 0) - step.sp.at);
                    } else if (push || step.who != 0) {
                        vague = vague || step.sp.kind == Pointed::Unknown;
                        lost = lost || step.sp.kind == Pointed::Lost;
                    }
                    loaded = loaded || step.sp.kind == Pointed::Lost;
                }
            }
        }
        for (bool changed = true; changed;) {
            changed = false;
            for (const FuncId f : order) {
                int most = depth[f];
                for (const Body& b : routines[f].bodies) {
                    for (const Step& step : b.steps) {
                        for (uint32_t c = step.call; c < step.call + step.count; c++) {
                            if (calls[c].sp.kind != Pointed::Relative) continue;
                            for (const FuncId g : calls[c].to) most = std::max(most, depth[g] - calls[c].sp.at);
                        }
                    }
                }
                most = std::min(most, ENDLESS);
                changed = changed || most != depth[f];
                depth[f] = most;
            }
        }
        // Each handler can be there once, unless it can interrupt itself.
        int by_handlers = 0;
        std::array<uint8_t, 5> inside{};
        for (size_t n = 0; n < handlers.size(); n++) {
            if (!handlers[n] || !routines[*handlers[n]].reached) continue;
            by_handlers += depth[*handlers[n]] + 2;
            inside[n] = nested(*handlers[n]);
        }
        for (size_t round = 0; round < inside.size(); round++) {
            for (uint8_t& all : inside) {
                for (size_t n = 0; n < inside.size(); n++) {
                    if ((all >> n & 1) != 0) all |= inside[n];
                }
            }
        }
        for (size_t n = 0; n < inside.size(); n++) vague = vague || (inside[n] >> n & 1) != 0;
        std::vector<uint8_t> found(BYTES, 0);
        if (lost || (vague && loaded)) {
            std::fill(found.begin(), found.end(), uint8_t{1});
            loud_stack = true;
            return found;
        }
        std::vector<uint8_t> used(BYTES, 0);
        for (const Place& x : places) {
            if (x.pushed || x.more) continue;
            for (const auto& [y, z] : x.cells) std::fill(used.begin() + y, used.begin() + z + 1, uint8_t{1});
        }
        const auto is_free = [&](int at) {
            std::vector<Span> bytes;
            add_bytes(bytes, static_cast<uint16_t>(at), static_cast<uint16_t>(at), std::nullopt, banked);
            return std::none_of(bytes.begin(), bytes.end(), [&](const Span& x) { return used[x.first] != 0; });
        };
        // From the highest byte that is used down.
        const auto use = [&](uint16_t top, int bytes) {
            const uint32_t floor = is_tracked(a.rom->first_address(top)) ? (top >= 0xFF80 ? 0xFF80 : 0xC000) : UINT32_MAX;
            if (floor == UINT32_MAX) {
                loud_stack = true;
                return;
            }
            const int first = static_cast<int>(floor);
            int low = std::max(bytes >= ENDLESS ? top : top - bytes - by_handlers + 1, first);
            while ((vague || bytes >= ENDLESS) && low > first && is_free(low - 1)) low--;
            Ranges r;
            r.add(static_cast<uint16_t>(low), top);
            for (const auto& [x, y] : places[bytes_in(r)].cells) std::fill(found.begin() + x, found.begin() + y + 1, uint8_t{1});
        };
        for (const FuncId f : order) {
            for (const Body& b : routines[f].bodies) {
                for (const Step& step : b.steps) {
                    const bool push = step.wiring->at == Wiring::Push;
                    const uint16_t sp = static_cast<uint16_t>(step.sp.at);
                    if (step.sp.kind == Pointed::Fixed && (push || step.who != 0)) use(static_cast<uint16_t>(sp - 1), push ? 2 : 0);
                    for (uint32_t c = step.call; c < step.call + step.count; c++) {
                        if (calls[c].sp.kind != Pointed::Fixed) continue;
                        for (const FuncId g : calls[c].to) use(static_cast<uint16_t>(calls[c].sp.at + 1), depth[g] + 2);
                    }
                }
            }
        }
        return found;
    }

    // ----- Facts -----

    /// Give a number to each run of bytes that nothing in the program tells apart.
    void number_facts(const std::vector<uint8_t>& stacks) {
        std::vector<uint8_t> starts(BYTES + 1, 0);
        for (uint32_t b = 0; b <= 1 + WORK_BANKS; b++) starts[b * PAGE] = 1;
        for (const Place& x : places) {
            for (const auto& [first, last] : x.cells) starts[first] = starts[last + 1] = 1;
        }
        for (uint32_t n = 1; n < BYTES; n++) {
            if (stacks[n] != stacks[n - 1] || pinned[n] != pinned[n - 1]) starts[n] = 1;
        }
        out.facts.resize(BYTES);
        count = CELLS;
        for (uint32_t n = 0; n < BYTES; n++) {
            if (n > 0 && starts[n] != 0) count++;
            out.facts[n] = count;
        }
        count++;
        fixed.assign(count, 0);
        stacked.assign(count, 0);
        for (uint32_t n = 0; n < BYTES; n++) stacked[out.facts[n]] |= stacks[n];
        for (uint32_t n = 0; n < BYTES; n++) fixed[out.facts[n]] |= stacks[n] | pinned[n];
        for (Place& x : places) {
            bool shared = x.kind == Place::Loose || x.kind == Place::Anywhere, other = x.kind == Place::Anywhere || x.more;
            for (auto& [first, last] : x.cells) {
                for (uint32_t n = first; n <= last; n++) (stacks[n] != 0 ? shared : other) = true;
                first = out.facts[first];
                last = out.facts[last];
            }
            on_stack.push_back(shared);
            also_elsewhere.push_back(other);
        }
    }

    // ----- Going back -----

    /// What matters after the routine that is being looked at, by fact, and when registers do.
    const std::vector<uint8_t>* own = nullptr;
    Mask certain = 0;
    /// Routines whose callers are to be looked at again, or that are themselves.
    std::vector<uint8_t> todo;
    /// How many facts do not matter after each of them, as far as is known. Slots do not count.
    std::vector<uint32_t> unknown;

    bool does_matter(Mask m, uint32_t x) const { return (m & certain) != 0 || ((m & SAME) != 0 && (*own)[x] != 0); }
    /// The condition for one thing, to be used for another one.
    Mask apart(Mask m, uint32_t x) const {
        if ((m & SAME) == 0) return m;
        return static_cast<Mask>((m & ~SAME) | ((*own)[x] != 0 ? ALWAYS : 0));
    }

    /// When what is stored at a place matters.
    Mask stored(uint32_t id, const Mask* m) const {
        const Place& x = places[id];
        switch (x.kind) {
            case Place::Slot: return loud_stack ? ALWAYS : apart(m[slot(x.slot)], slot(x.slot)) | apart(m[STACK], STACK);
            case Place::Cells: break;
            default: return ALWAYS;
        }
        if (x.more || (x.pushed && loud_stack)) return ALWAYS;
        Mask all = x.pushed ? apart(m[STACK], STACK) : Mask{0};
        for (const auto& [first, last] : x.cells) {
            for (uint32_t c = first; c <= last; c++) all |= !x.pushed && fixed[c] != 0 ? ALWAYS : apart(m[c], c);
        }
        return all;
    }
    /// Whether a pointer leads to a place that can be on a stack or somewhere else. Then it is taken for
    /// granted that it does not look at what others have saved on the stack.
    bool may_be_stack(uint32_t id) const { return !places[id].pushed && on_stack[id] != 0 && also_elsewhere[id] != 0; }
    /// The routine reads what it has put on the stack itself, which starts at `sp`, and its return
    /// address. If it is not known where that is, everything on a stack.
    void look_at_own_stack(const Pointed& sp, Mask v, Mask* m) const {
        if (sp.kind == Pointed::Relative) {
            if (sp.at < LOWEST) m[STACK] |= v;
            for (int n = std::max(sp.at, LOWEST); n < 2; n++) m[slot(n)] |= v;
        } else if (sp.kind == Pointed::Fixed) {
            for (uint32_t at = static_cast<uint16_t>(sp.at); at < 0xFFFF; at++) {
                const uint16_t x = a.rom->first_address(static_cast<uint16_t>(at));
                std::vector<Span> bytes;
                if (is_tracked(x)) add_bytes(bytes, x, x, std::nullopt, banked);
                if (bytes.empty() || stacked[out.facts[bytes[0].first]] == 0) break;
                for (const auto& [b, _] : bytes) m[out.facts[b]] |= v;
            }
        } else {
            for (uint32_t x = STACK; x < CELLS; x++) m[x] |= v;
            for (uint32_t c = CELLS; c < count; c++) m[c] |= stacked[c] != 0 ? v : Mask{0};
        }
    }
    /// Something reads a place, and what it gets matters under the condition `v`. `sp` is where the stack
    /// pointer is, if a pointer leads there.
    void fetched(uint32_t id, Mask v, Mask* m, const Pointed* sp = nullptr) const {
        const Place& x = places[id];
        if (sp && may_be_stack(id)) {
            const auto read = [&](uint32_t first, uint32_t last) {
                for (uint32_t c = first; c <= last; c++) m[c] |= stacked[c] == 0 ? v : Mask{0};
            };
            if (x.kind == Place::Anywhere) read(CELLS, count - 1);
            for (const auto& [first, last] : x.cells) read(first, last);
            look_at_own_stack(*sp, v, m);
            return;
        }
        if (x.kind == Place::Slot) {
            m[slot(x.slot)] |= v;
            return;
        }
        if (on_stack[id] != 0 && !x.pushed) m[STACK] |= v;
        if (x.kind == Place::Loose) {
            m[STACK] |= v;
            for (uint32_t s = SLOTS; s < CELLS; s++) m[s] |= v;
        }
        if (x.kind == Place::Anywhere || x.kind == Place::Loose) {
            for (uint32_t c = x.kind == Place::Anywhere ? SLOTS : CELLS; c < count; c++) m[c] |= v;
            return;
        }
        for (const auto& [first, last] : x.cells) {
            for (uint32_t c = first; c <= last; c++) m[c] |= v;
        }
    }
    void forget(uint32_t id, Mask* m) const {
        const Place& x = places[id];
        if (!x.one) return;
        if (x.kind == Place::Slot) m[slot(x.slot)] = 0;
        if (x.kind == Place::Cells) m[x.cells[0].first] = 0;
    }

    /// What matters before an instruction, given what matters after it.
    void back(const Step& step, Mask* m) const {
        const Wiring& w = *step.wiring;
        constexpr uint32_t ALL_REGISTERS = (1u << REGISTERS) - 1;
        constexpr std::array<uint32_t, 9> ADDRESS = {0, bit(reg::B) | bit(reg::C), bit(reg::D) | bit(reg::E), HL, bit(reg::C), 0, 0, 0, 0};
        const uint32_t address = ADDRESS[w.at];
        std::array<Mask, 4> needed{};
        for (uint8_t n = 0; n < w.count; n++) {
            const uint32_t to = w.parts[n].to;
            for (uint32_t r = to & ALL_REGISTERS; r != 0; r &= r - 1) needed[n] |= m[std::countr_zero(r)];
            if ((to & Wiring::STORED) != 0) needed[n] |= stored(step.low, m);
            if ((to & Wiring::STORED_NEXT) != 0) needed[n] |= stored(step.high, m);
        }
        for (uint8_t n = 0; n < w.count; n++) {
            const uint32_t to = w.parts[n].to;
            for (uint32_t r = to & ALL_REGISTERS; r != 0; r &= r - 1) m[std::countr_zero(r)] = 0;
            if ((to & Wiring::STORED) != 0) forget(step.low, m);
            if ((to & Wiring::STORED_NEXT) != 0) forget(step.high, m);
        }
        const auto need = [&](uint32_t from, Mask v) {
            if (v == 0) return;
            for (uint32_t r = from & ALL_REGISTERS; r != 0; r &= r - 1) m[std::countr_zero(r)] |= v;
            if ((from & Wiring::READ) != 0) fetched(step.low, v, m, &step.sp);
            if ((from & Wiring::READ_NEXT) != 0) fetched(step.high, v, m, &step.sp);
            if ((from & (Wiring::READ | Wiring::READ_NEXT)) != 0) {
                for (uint32_t r = address; r != 0; r &= r - 1) m[std::countr_zero(r)] |= v;
            }
        };
        for (uint8_t n = 0; n < w.count; n++) need(w.parts[n].from, needed[n]);
        need(w.decides, ALWAYS);
        // With another address it would change something else.
        if (w.stores()) need(address, ALWAYS);
        if (step.code != NOWHERE) fetched(step.code, ALWAYS, m);
        if (step.copied != NOWHERE) fetched(step.copied, ALWAYS, m, &step.sp);
    }

    /// When something matters before a routine is entered. `made` says when it does at the start of the
    /// routine, `m` is what matters after that, and `same` is about the thing itself.
    static Mask through(Mask made, const Mask* m, Mask same) {
        Mask all = made & ALWAYS;
        if ((made & SAME) != 0) all |= same;
        for (uint32_t r = made & (SAME - 1u); r != 0; r &= r - 1) all |= m[std::countr_zero(r)];
        return all;
    }

    /// Whether anything matters that can be on a stack.
    bool on_any_stack(const Mask* m) const {
        for (uint32_t x = STACK; x < count; x++) {
            if ((x < CELLS || stacked[x] != 0) && does_matter(m[x], x)) return true;
        }
        return false;
    }

    void matters_after(FuncId g, uint32_t x) {
        uint8_t& known = out.after[g][x];
        if (known != 0) return;
        if (x < SLOTS || x >= CELLS) unknown[g]--;
        known = 1;
        todo[g] = 1;
    }

    /// Go back through routine `g`, which was entered with the stack pointer `sp`. What matters
    /// before is added to `before`.
    void enter(FuncId g, const Pointed& sp, const Mask* m, Mask* before) {
        if (!routines[g].reached) {
            // The way there never runs, or nothing is known about it.
            if (!a.never_run.contains(a.f[g].first())) std::fill(before, before + count, ALWAYS);
            return;
        }
        const std::vector<Mask>& made = made_of[g];
        const auto pass = [&](uint32_t x) {
            if (does_matter(m[x], x)) matters_after(g, x);
            before[x] |= through(made[x], m, m[x]);
        };
        for (uint32_t x = 0; x <= STACK; x++) pass(x);
        for (uint32_t x = CELLS; x < count; x++) pass(x);
        if (sp.kind == Pointed::Relative) {
            for (int n = LOWEST; n < HIGHEST; n++) {
                // The same byte, counted from where the caller has its return address. What is too far
                // away for that is only known as a part of the stack.
                const int here = n + sp.at;
                if (has_slot(here) && does_matter(m[slot(here)], slot(here))) matters_after(g, slot(n));
                if (!has_slot(n - sp.at)) before[slot(n)] |= m[slot(n)];
                else before[slot(n)] |= through(made[slot(n - sp.at)], m, m[slot(n)]);
            }
            return;
        }
        if (sp.kind != Pointed::Fixed && on_any_stack(m)) matters_after(g, STACK);
        for (int n = LOWEST; n < HIGHEST; n++) {
            const uint16_t at = a.rom->first_address(static_cast<uint16_t>(sp.at + n));
            const Mask read = through(made[slot(n)] & ~SAME, m, 0);
            if (sp.kind == Pointed::Fixed && is_tracked(at)) {
                std::vector<Span> bytes;
                add_bytes(bytes, at, at, std::nullopt, banked);
                for (const auto& [b, _] : bytes) {
                    const uint32_t c = out.facts[b];
                    // Where the stack cannot get to, it is an ordinary cell.
                    if (stacked[c] != 0 && does_matter(m[c], c)) matters_after(g, slot(n));
                    before[c] |= read;
                }
                continue;
            }
            if (sp.kind == Pointed::Fixed) matters_after(g, slot(n));
            if (read == 0) continue;
            before[STACK] |= read;
            for (uint32_t c = CELLS; c < count; c++) before[c] |= stacked[c] != 0 ? read : Mask{0};
        }
        for (uint32_t s = SLOTS; s < CELLS; s++) before[s] |= m[s];
    }

    std::vector<Mask> now, sum, more;

    /// Go back through all routines that an instruction calls. If there are several calls, one can lead
    /// to the next, in an order that is not known here.
    void back_through_calls(const Step& step, std::vector<Mask>& m) {
        if (step.count > 1) {
            for (bool changed = true; changed;) {
                more = m;
                for (uint32_t c = step.call; c < step.call + step.count; c++) {
                    for (const FuncId g : calls[c].to) enter(g, calls[c].sp, m.data(), more.data());
                }
                changed = more != m;
                m.swap(more);
            }
        }
        sum.assign(count, 0);
        for (uint32_t c = step.call; c < step.call + step.count; c++) {
            for (const FuncId g : calls[c].to) enter(g, calls[c].sp, m.data(), sum.data());
        }
        m.swap(sum);
    }

    /// What a handler makes of the facts, without those that it leaves alone.
    struct Handler {
        FuncId id;
        /// What it reads in any case, by fact and as a list.
        std::vector<uint8_t> reads;
        std::vector<uint32_t> list;
        /// What it only uses for registers that it does not restore.
        std::vector<std::pair<uint32_t, Mask>> depends;
    };
    std::array<std::optional<Handler>, 5> running;

    void look_at_handlers(uint8_t who) {
        for (size_t n = 0; n < handlers.size(); n++) {
            running[n].reset();
            if ((who >> n & 1) == 0 || !handlers[n] || !routines[*handlers[n]].reached) continue;
            Handler h{*handlers[n], std::vector<uint8_t>(count, 0), {}, {}};
            const std::vector<Mask>& made = made_of[h.id];
            // What it reads above its return address belongs to the code that it interrupts.
            Mask above = 0;
            for (int s = 2; s < HIGHEST; s++) above |= made[slot(s)] & ~SAME;
            for (uint32_t x = 0; x < count; x++) {
                const bool frame = x >= STACK && x < CELLS;
                Mask v = made[frame ? STACK : x] & ~SAME;
                if (frame || stacked[x] != 0) v |= above;
                if ((v & ALWAYS) != 0) {
                    h.reads[x] = 1;
                    h.list.push_back(x);
                } else if (v != 0) {
                    h.depends.emplace_back(x, v);
                }
            }
            running[n] = std::move(h);
        }
    }

    /// The facts that an instruction can have changed, if they are few.
    std::vector<uint32_t> touched;

    /// Interrupts can arrive before an instruction: what their handlers read matters there, and what
    /// matters there does so after the handlers. With `few`, only what is in `touched` has changed since
    /// the same was done for the next instruction. `moved` says whether the stack pointer has.
    void interrupt(const Step& step, std::vector<Mask>& m, bool few, bool moved) {
        for (size_t n = 0; n < running.size(); n++) {
            if ((step.who >> n & 1) == 0 || !running[n]) continue;
            const Handler& h = *running[n];
            for (const uint32_t x : few ? touched : h.list) {
                if (h.reads[x] != 0) m[x] = ALWAYS;
            }
            for (bool changed = !h.depends.empty(); changed;) {
                changed = false;
                for (const auto& [x, v] : h.depends) {
                    const Mask then = m[x] | through(v, m.data(), 0);
                    changed = changed || then != m[x];
                    m[x] = then;
                }
            }
            const auto look = [&](uint32_t x) {
                if ((x < SLOTS || x >= CELLS) && does_matter(m[x], x)) matters_after(h.id, x);
            };
            if (few) {
                for (const uint32_t x : touched) look(x);
                for (const auto& [x, _] : h.depends) look(x);
            } else if (unknown[h.id] != 0) {
                for (uint32_t x = 0; x < count; x++) look(x);
            }
            if ((!few || moved) && out.after[h.id][STACK] == 0 && matters_below(step.sp, m.data())) matters_after(h.id, STACK);
        }
    }

    /// Whether something matters below the stack pointer, where a handler can have stored something
    /// else in the meantime.
    bool matters_below(const Pointed& sp, const Mask* m) const {
        if (sp.kind == Pointed::Unknown || sp.kind == Pointed::Lost) return on_any_stack(m);
        for (int n = LOWEST; n < HIGHEST; n++) {
            if (sp.kind == Pointed::Relative) {
                if (n < sp.at && does_matter(m[slot(n)], slot(n))) return true;
                continue;
            }
            const uint16_t at = a.rom->first_address(static_cast<uint16_t>(sp.at + n));
            if (n >= 0 || !is_tracked(at)) continue;
            std::vector<Span> bytes;
            add_bytes(bytes, at, at, std::nullopt, banked);
            for (const auto& [b, _] : bytes) {
                if (stacked[out.facts[b]] != 0 && does_matter(m[out.facts[b]], out.facts[b])) return true;
            }
        }
        return false;
    }

    /// Note which facts `back` can change for an instruction. Returns whether they are few.
    bool find_touched(const Step& step) {
        constexpr size_t FEW = 64;
        touched.clear();
        if (step.count > 0 || step.open || step.code != NOWHERE || step.copied != NOWHERE) return false;
        for (uint32_t x = 0; x <= STACK; x++) touched.push_back(x);
        for (const uint32_t id : {step.low, step.high}) {
            if (id == NOWHERE) continue;
            const Place& x = places[id];
            if (x.kind == Place::Loose || x.kind == Place::Anywhere || may_be_stack(id)) return false;
            if (x.kind == Place::Slot) touched.push_back(slot(x.slot));
            for (const auto& [first, last] : x.cells) {
                if (touched.size() + last - first > FEW) return false;
                for (uint32_t c = first; c <= last; c++) touched.push_back(c);
            }
        }
        return true;
    }

    /// Code that was not found runs here, with the stack pointer at `sp`. It can read everything but what
    /// others have saved on the stack: that is above the return address which it finds, or left over
    /// below the stack pointer.
    void run_unknown(const Pointed& sp) {
        // Without its return address, the first thing it finds is what others have saved.
        if (sp.kind == Pointed::Relative && sp.at > 0) {
            now.assign(count, ALWAYS);
            return;
        }
        for (uint32_t x = 0; x < count; x++) {
            if (x < REGISTERS || (x >= CELLS && stacked[x] == 0)) now[x] = ALWAYS;
        }
        look_at_own_stack(sp, ALWAYS, now.data());
    }
    /// The same after an instruction, or after everything that it calls has returned.
    void run_unknown_after(const Step& step, const Instr& i, bool returned) {
        Pointed sp = step.sp;
        switch (step.switched ? Flow::Next : i.flow().kind) {
            case Flow::Jump: case Flow::JumpIf: case Flow::JumpHl: break;
            case Flow::Ret: case Flow::RetIf: case Flow::Reti: sp.at += 2; break;
            case Flow::Call: case Flow::CallIf:
                // All that is on the stack is above the return address of a routine that is called.
                if (!returned) sp = {Pointed::Relative, 0};
                break;
            default: sp = {Pointed::Relative, 1}; break;
        }
        run_unknown(sp);
    }

    /// Go back through a scope.
    void go_back(const Body& b, const std::vector<Mask>& starts, const std::vector<Mask>& at_exit) {
        const auto add = [&](const std::vector<uint32_t>& ways, std::vector<Mask>& to) {
            for (const uint32_t way : ways) {
                const Mask* from = way == EXIT_WAY ? at_exit.data() : starts.data() + size_t{way} * count;
                for (uint32_t x = 0; x < count; x++) to[x] |= from[x];
            }
        };
        const Step* last = b.steps.empty() ? nullptr : &b.steps.back();
        // If it is not known where the routines called at the end return to, that can be anywhere.
        now.assign(count, b.lost || (b.open && !last) ? ALWAYS : Mask{0});
        const std::vector<Instr>& code = a.sc[b.scope].instrs;
        if (b.open && last) run_unknown_after(*last, code[b.steps.size() - 1], true);
        add(b.through, now);
        for (size_t n = b.steps.size(); n-- > 0;) {
            const Step& step = b.steps[n];
            if (step.count > 0) back_through_calls(step, now);
            if (&step == last) add(b.direct, now);
            if (step.open || (&step == last && b.open)) run_unknown_after(step, code[n], false);
            back(step, now.data());
            if (&step == last) add(b.past, now);
            if (step.who != 0) {
                // What the same handlers do has been counted at the next instruction.
                const Step* next = &step == last ? nullptr : &b.steps[n + 1];
                const bool few = next && (step.who & ~next->who) == 0 && find_touched(step);
                interrupt(step, now, few, !next || step.sp != next->sp || step.wiring->at != Wiring::Nowhere);
            }
        }
        if (!last) add(b.direct, now);
    }

    void solve(FuncId f) {
        Routine& r = routines[f];
        own = &out.after[f];
        certain = ALWAYS;
        for (uint32_t x = 0; x < REGISTERS; x++) {
            if ((*own)[x] != 0) certain |= static_cast<Mask>(1u << x);
        }
        look_at_handlers(r.who);
        std::vector<Mask> at_exit(count, SAME);
        for (uint32_t x = 0; x < REGISTERS; x++) at_exit[x] = static_cast<Mask>(1u << x);
        std::vector<Mask> starts(r.bodies.size() * count, 0);
        std::set<uint32_t> queue;
        for (uint32_t n = 0; n < r.bodies.size(); n++) queue.insert(n);
        while (!queue.empty()) {
            const uint32_t n = *queue.begin();
            queue.erase(queue.begin());
            go_back(r.bodies[n], starts, at_exit);
            Mask* known = starts.data() + size_t{n} * count;
            bool changed = false;
            for (uint32_t x = 0; x < count; x++) {
                changed = changed || (now[x] & ~known[x]) != 0;
                known[x] |= now[x];
            }
            if (changed) queue.insert(r.before[n].begin(), r.before[n].end());
        }
        for (const auto& [g, way] : r.left) {
            const Mask* from = way == EXIT_WAY ? at_exit.data() : starts.data() + size_t{way} * count;
            if (left[g].empty()) left[g].assign(count, 0);
            for (uint32_t x = 0; x < count; x++) left[g][x] |= does_matter(from[x], x) ? 1 : 0;
        }
        const Mask* first = starts.data() + size_t{r.first} * count;
        bool changed = false;
        for (uint32_t x = 0; x < count; x++) {
            changed = changed || (first[x] & ~made_of[f][x]) != 0;
            made_of[f][x] |= first[x];
        }
        if (!changed) return;
        for (const FuncId g : r.callers) todo[g] = 1;
        if (a.f[f].kind.tag != Kind::Interrupt) return;
        for (const FuncId g : order) {
            if ((routines[g].who >> a.f[f].kind.n & 1) != 0) todo[g] = 1;
        }
    }

    void run() {
        read_program();
        number_facts(find_stacks());
        todo.assign(a.f.size(), 0);
        unknown.assign(a.f.size(), 0);
        out.after.resize(a.f.size());
        uint8_t arrive = 0;
        for (const FuncId f : order) arrive |= routines[f].who;
        for (const FuncId f : order) {
            const Kind kind = a.f[f].kind;
            // Nobody knows what comes after these.
            const bool all = kind.tag == Kind::Main || kind.tag == Kind::Extra ||
                             (kind.tag == Kind::Interrupt && (arrive >> kind.n & 1) == 0);
            out.after[f].assign(count, all);
            unknown[f] = all ? 0 : SLOTS + count - CELLS;
            made_of[f].assign(count, 0);
            todo[f] = 1;
        }
        // What matters at the start of a routine is of use to its callers, and what matters after it
        // to those that it calls.
        for (bool changed = true; changed;) {
            changed = false;
            const auto look = [&](FuncId f) {
                if (std::exchange(todo[f], uint8_t{0}) == 0) return;
                solve(f);
                changed = true;
            };
            for (const FuncId f : order) look(f);
            for (size_t n = order.size(); n-- > 0;) look(order[n]);
        }
        collect();
    }

    /// What is said about a routine is about all code that is walked for it.
    void collect() {
        const auto add = [&](std::vector<uint8_t>& to, const std::vector<uint8_t>& others) {
            if (others.empty()) return false;
            if (to.empty()) {
                to = others;
                return true;
            }
            bool changed = false;
            for (uint32_t x = 0; x < count; x++) {
                changed = changed || (others[x] != 0 && to[x] == 0);
                to[x] |= others[x];
            }
            return changed;
        };
        for (FuncId f = 0; f < a.f.size(); f++) add(out.after[f], left[f]);
        for (bool changed = true; changed;) {
            changed = false;
            for (FuncId f = 0; f < a.f.size(); f++) {
                for (const FuncId g : alike[f]) changed |= add(out.after[f], out.after[g]);
            }
        }
        for (auto& all : out.after) {
            if (all.empty()) continue;
            for (uint32_t c = CELLS; c < count; c++) all[c] |= fixed[c];
        }
    }
};

Liveness::Liveness(Analyzer& analyzer) : a(analyzer) {
    // Whatever is missing could read anything.
    if (a.stopped) return;
    Work(*this, analyzer).run();
}

bool Liveness::matters(FuncId id, Key k) const {
    if (id >= after.size() || after[id].empty()) return true;
    const std::vector<uint8_t>& all = after[id];
    if (k < REGISTERS) return all[k] != 0;
    std::vector<Span> bytes;
    const bool banked = a.leads.banks.work != 0;
    if (is_mem(k)) {
        const uint16_t at = static_cast<uint16_t>(k);
        if (!is_tracked(at)) return true;
        add_bytes(bytes, at, at, at >= 0xD000 && at < 0xE000 ? bank_in(k) : std::nullopt, banked);
    } else if (is_sym(k)) {
        const Ranges* reach = reaches.get(a.ar.eval(k & ~SYM));
        constexpr uint16_t RAM = 1u << 4 | 1u << 9;
        if (!reach || reach->empty() || !reach->certain() || (reach->areas() & ~RAM) != 0 || reach->contains(0xFFFF)) return true;
        for (const auto& r : reach->runs()) add_bytes(bytes, r.first, r.last, std::nullopt, banked);
    } else {
        return true;
    }
    return std::any_of(bytes.begin(), bytes.end(), [&](const Span& x) {
        for (uint32_t f = facts[x.first]; f <= facts[x.second]; f++) {
            if (all[f] != 0) return true;
        }
        return false;
    });
}

}  // namespace gblanes
