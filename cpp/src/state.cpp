#include "state.hpp"

#include <algorithm>
#include <format>
#include <stdexcept>

namespace gblanes {

namespace {

/// Trees with more nodes than this are cut off and treated as unknown.
constexpr uint16_t MAX_WEIGHT = 400;

/// Registers whose value changes without the CPU writing them.
bool is_live_hardware(uint16_t a) {
    // Without power, all registers of the sound hardware are cleared.
    if (a >= 0xFF10 && a < 0xFF40) return true;
    switch (a) {
        case 0xFF00: case 0xFF01: case 0xFF02: case 0xFF04: case 0xFF05: case 0xFF0F: case 0xFF41:
        case 0xFF44: case 0xFF55: case 0xFF69: case 0xFF6B: case 0xFF76: case 0xFF77:
            return true;
        // The speed changes with `stop`, and writing a color selects the next one.
        case 0xFF4C: case 0xFF4D: case 0xFF56: case 0xFF68: case 0xFF6A: return true;
        default: return false;
    }
}

/// I/O register contents when the boot ROM hands over, for a DMG.
std::optional<uint8_t> io_after_boot(uint16_t a, bool cgb) {
    auto either = [cgb](int color, int dmg) { return static_cast<uint8_t>(cgb ? color : dmg); };
    switch (a) {
        case 0xFF06: case 0xFF17: case 0xFF21: case 0xFF22: case 0xFF42: case 0xFF43: case 0xFF45:
        case 0xFF4A: case 0xFF4B:
            return uint8_t{0x00};
        case 0xFF07: return uint8_t{0xF8};
        case 0xFF10: return uint8_t{0x80};
        case 0xFF11: case 0xFF14: case 0xFF19: case 0xFF1E: case 0xFF23: return uint8_t{0xBF};
        case 0xFF12: case 0xFF25: return uint8_t{0xF3};
        case 0xFF13: case 0xFF18: case 0xFF1B: case 0xFF1D: case 0xFF20: return uint8_t{0xFF};
        case 0xFF16: return uint8_t{0x3F};
        case 0xFF1A: return uint8_t{0x7F};
        case 0xFF1C: return uint8_t{0x9F};
        case 0xFF24: return uint8_t{0x77};
        case 0xFF40: return uint8_t{0x91};
        case 0xFF46: return either(0x00, 0xFF);
        case 0xFF47: return uint8_t{0xFC};
        case 0xFF4F: return either(0xFE, 0xFF);
        case 0xFF70: return either(0xF8, 0xFF);
        case 0xFFFF: return uint8_t{0x00};
        default: return std::nullopt;
    }
}

E offset(Arena& ar, E e, uint16_t by) { return ar.make(Op::Add16, e, ar.k(by)); }

/// Trees that have grown too large are read, which usually makes them small. What
/// is still too large gets a symbol that stands for it.
E within_limits(Arena& ar, E v, Loc at, Key k) {
    if (ar.weight(v) <= MAX_WEIGHT) return v;
    v = ar.eval(v);
    return ar.weight(v) <= MAX_WEIGHT ? v : ar.sym(Op::Long, at, k, v);
}

/// Operand field: B C D E H L [HL] A.
constexpr int AT_HL = 6;
constexpr std::array<uint32_t, 8> R8 = {reg::B, reg::C, reg::D, reg::E, reg::H, reg::L, 0, reg::A};
/// First half of a register pair; the second one follows.
constexpr std::array<uint32_t, 3> R16 = {reg::B, reg::D, reg::H};

}  // namespace

bool changes_by_itself(uint16_t a, bool cgb) {
    // Games fill the sprite table, and on a Color also video memory, by DMA. There is no
    // memory between the sprite table and the registers.
    return is_live_hardware(a) || (a >= 0xFE00 && a < 0xFF00) || (cgb && a >= 0x8000 && a < 0xA000);
}

uint8_t unused_bits(uint16_t a, bool cgb) {
    if (a < 0xFF00 || a >= 0xFF80) return 0;
    if (a >= 0xFF4C && !cgb) return 0xFF;
    switch (a) {
        case 0xFF07: case 0xFF70: return 0xF8;
        case 0xFF4F: case 0xFF6C: return 0xFE;
        case 0xFF75: return 0x8F;
        case 0xFF72: case 0xFF73: case 0xFF74: return 0;
        default: return a == 0xFF03 || (a >= 0xFF08 && a < 0xFF0F) || a >= 0xFF4E ? 0xFF : 0;
    }
}

bool reads_back(const Rom& rom, uint16_t a, bool cgb) {
    return rom.has_cell(a) && !changes_by_itself(a, cgb) && unused_bits(a, cgb) == 0;
}

E selected_work_bank(Arena& ar, E v) {
    v = ar.eval(ar.bin(Op::And, v, ar.k(7)));
    return ar.is(v, 0) ? ar.k(1) : v;
}

E initial(Arena& ar, Origin origin, bool cgb, Key k) {
    if (origin.routine) return ar.sym(Op::In, *origin.routine, k, 0);
    if (is_mem(k)) {
        if (const auto v = io_after_boot(static_cast<uint16_t>(k), cgb)) return ar.k(*v);
    }
    return ar.sym(Op::Init, k, 0, 0);
}

E tree_of(Arena& ar, Key k, Content c) {
    return c.kind == 0 ? c.id : ar.sym(static_cast<Op>(c.kind & 0xFF), c.id, k, c.kind >> 8);
}

Content content_of(const Arena& ar, Key k, E v) {
    const Node n = ar.node(v);
    const bool own = (n.op == Op::In || n.op == Op::Phi || n.op == Op::Out) && n.b == k && n.c == 0;
    return own ? Content{static_cast<uint32_t>(n.op), n.a} : Content{0, v};
}

State State::at_reset(Arena& ar, bool cgb) {
    unsigned af = 0x01B0, bc = 0x0013, de = 0x00D8, hl = 0x014D;
    if (cgb) af = 0x1180, bc = 0x0000, de = 0xFF56, hl = 0x000D;
    // A DMG leaves H and C clear if the header checksum byte is zero.
    if (!cgb && ar.rom->data[0x14D] == 0) af = 0x0180;
    const unsigned vals[NREG] = {
        af >> 8, bc >> 8, bc & 0xFF, de >> 8, de & 0xFF, hl >> 8, hl & 0xFF,
        af >> 7 & 1, af >> 6 & 1, af >> 5 & 1, af >> 4 & 1, 0xFFFE, 0, 1, 0, 0, 0, 0,
    };
    State st;
    for (uint32_t i = 0; i < NREG; i++) st.r[i] = ar.k(static_cast<uint16_t>(vals[i]));
    return st;
}

State State::at_entry(Arena& ar, uint32_t f) {
    State st;
    for (uint32_t i = 0; i < NREG; i++) st.r[i] = ar.sym(Op::In, f, i, 0);
    return st;
}

E State::stored(Arena& ar, Origin origin, bool cgb, Key k) const {
    if (k < NREG) return r[k];
    if (const auto c = mem.get(k)) return tree_of(ar, k, *c);
    return initial(ar, origin, cgb, k);
}

E State::get(Arena& ar, Origin origin, bool cgb, const Leads& leads, Key k, uint32_t at) const {
    const E v = stored(ar, origin, cgb, k);
    if (k < NREG) return v;
    const bool changed = is_blurred(leads, k);
    // Behind a pointer there can be anything then.
    if (is_sym(k)) return changed ? ar.make_load(k & ~SYM, bank_expr(ar), at) : v;
    return changed || may_be_hit(ar, leads, k) ? ar.sym(Op::Vol, v, k, at) : v;
}

bool State::may_be_hit(const Arena& ar, const Leads& leads, Key k) const {
    k = leads.banks.any(k);
    if (!leads.all.contains(k)) return false;
    bool hit = false;
    mem.upper().each([&](Key x, int size, Content) {
        for (Key n = 0; n < Key{1} << size && !hit; n++) {
            const PMap* cells = leads.to.get((x + n) & ~SYM);
            hit = cells && cells->contains(k) && is_loose(ar, x + n);
        }
    });
    return hit;
}

bool State::may_meet(const Arena& ar, const Leads& leads, E a, E b) {
    if (a == b) return true;
    const auto [x, i] = ar.base_offset(a);
    const auto [y, j] = ar.base_offset(b);
    if (x == y) {
        // Most of work RAM can be used at two addresses, and RAM that keeps half bytes at many.
        if (((i - j) & 0xFFFF) == Rom::ECHO || ((j - i) & 0xFFFF) == Rom::ECHO || i == j) return true;
        if (ar.rom->mbc != Mbc::Mbc2 || (i - j) % Rom::HALF_CELLS != 0) return false;
    }
    const PMap* mine = leads.of(a);
    const PMap* theirs = leads.of(b);
    return !mine || !theirs || share_cells(*mine, *theirs);
}

bool share_cells(const PMap& a, const PMap& b) {
    bool found = false;
    a.each([&](Key k, int size, Content) {
        if (found) return;
        b.within(k, size, [&](Key, int, PMap::Maybe c) { found = found || c; });
    });
    return found;
}

void State::look(Env& env, Key k) const {
    if (!env.trace || env.trace->written.contains(k) || !env.trace->looked_at.insert(k)) return;
    env.trace->found.insert(k, mem.get(k).value_or(NOTHING));
    if (blurred.contains(k)) env.trace->blurred.insert(k, {1, 0});
}

std::pair<uint32_t, uint32_t> registers_of(const Instr& i) {
    using namespace reg;
    const auto bit = [](uint32_t r) { return 1u << r; };
    constexpr uint32_t FLAGS = 1u << FZ | 1u << FN | 1u << FH | 1u << FC;
    constexpr uint32_t PAIRS[] = {1u << B | 1u << C, 1u << D | 1u << gblanes::reg::E, 1u << H | 1u << L, 1u << SP};
    const int y = i.op >> 3 & 7, z = i.op & 7, p = i.op >> 4 & 3;
    const uint32_t hl = PAIRS[2], a = bit(A), pair = PAIRS[p];
    uint32_t in = 0, out = 0;
    // An operand field: read from it, or write to it.
    const auto from = [&](int f) { in |= f == AT_HL ? hl : bit(R8[static_cast<size_t>(f)]); };
    const auto to = [&](int f) { (f == AT_HL ? in : out) |= f == AT_HL ? hl : bit(R8[static_cast<size_t>(f)]); };
    const Flow flow = i.flow();
    if (flow.conditional()) in |= bit(flow.cond == Cond::Nz || flow.cond == Cond::Z ? FZ : FC);
    if (flow.kind == Flow::JumpHl) in |= hl;
    if (flow.kind != Flow::Next) return {in, out};
    if (i.cb) {
        from(z);
        if (i.op >> 6 == 0) {
            if (y == 2 || y == 3) in |= bit(FC);
            to(z);
            out |= FLAGS;
        } else if (i.op >> 6 == 1) {
            out |= FLAGS & ~bit(FC);
        } else {
            to(z);
        }
        return {in, out};
    }
    switch (i.op) {
        case 0x00: case 0x10: case 0xF3: case 0xFB: case 0x08: break;
        case 0x76: in = (1u << NREG) - 1; break;
        case 0x01: case 0x11: case 0x21: case 0x31: out = pair; break;
        case 0x02: case 0x12: in = pair | a; break;
        case 0x0A: case 0x1A: in = pair, out = a; break;
        case 0x22: case 0x32: in = hl | a, out = hl; break;
        case 0x2A: case 0x3A: in = hl, out = hl | a; break;
        case 0x03: case 0x13: case 0x23: case 0x33: case 0x0B: case 0x1B: case 0x2B: case 0x3B: in = out = pair; break;
        case 0x09: case 0x19: case 0x29: case 0x39: in = hl | pair, out = hl | (FLAGS & ~bit(FZ)); break;
        case 0x07: case 0x0F: in = a, out = a | FLAGS; break;
        case 0x17: case 0x1F: in = a | bit(FC), out = a | FLAGS; break;
        case 0x27: in = a | FLAGS, out = a | FLAGS; break;
        case 0x2F: in = a, out = a | bit(FN) | bit(FH); break;
        case 0x37: out = bit(FC) | bit(FN) | bit(FH); break;
        case 0x3F: in = bit(FC), out = bit(FC) | bit(FN) | bit(FH); break;
        case 0xC1: case 0xD1: case 0xE1: out = pair; break;
        case 0xF1: out = a | FLAGS; break;
        case 0xC5: case 0xD5: case 0xE5: in = pair; break;
        case 0xF5: in = a | FLAGS; break;
        case 0xE0: case 0xEA: in = a; break;
        case 0xF0: case 0xFA: out = a; break;
        case 0xE2: in = a | bit(C); break;
        case 0xF2: in = bit(C), out = a; break;
        case 0xE8: out = FLAGS; break;
        case 0xF8: out = FLAGS | hl; break;
        case 0xF9: in = hl; break;
        default:
            if (i.op < 0x40 && (z == 4 || z == 5)) {
                from(y);
                to(y);
                out |= FLAGS & ~bit(FC);
            } else if (i.op < 0x40) {
                to(y);
            } else if (i.op < 0x80) {
                from(z);
                to(y);
            } else {
                in = a;
                if (i.op < 0xC0) from(z);
                if (y == 1 || y == 3) in |= bit(FC);
                out = FLAGS | (y == 7 ? 0 : a);
            }
    }
    return {in, out};
}

bool stores_to_memory(const Instr& i) {
    // `bit` only looks.
    if (i.cb) return (i.op & 7) == AT_HL && i.op >> 6 != 1;
    switch (i.op) {
        case 0x02: case 0x12: case 0x22: case 0x32: case 0x08: case 0x34: case 0x35: case 0x36: case 0xE0: case 0xE2: case 0xEA:
            return true;
        default: return i.is_push() || (i.op >= 0x70 && i.op < 0x78 && i.op != 0x76);
    }
}

std::vector<Key> State::separate(const Arena& ar, const Leads& leads, const std::function<bool(const PMap&)>& hit) {
    std::vector<Key> meant;
    mem.upper().each([&](Key x, int size, Content) {
        for (Key n = 0; n < Key{1} << size; n++) {
            if (!is_loose(ar, x + n)) continue;
            const PMap* cells = leads.to.get((x + n) & ~SYM);
            if (cells && hit(*cells)) meant.push_back(x + n);
        }
    });
    for (const Key x : meant) {
        mem.erase(x);
        blurred.erase(x);
        blur(leads, *leads.to.get(x & ~SYM));
    }
    return meant;
}

void State::blur_others(const Arena& ar, const Leads& leads, E addr, const PMap& among) {
    std::vector<Key> hit;
    among.upper().each([&](Key x, int size, Content) {
        for (Key n = 0; n < Key{1} << size; n++) {
            const E other = (x + n) & ~SYM;
            if (other != addr && is_loose(ar, x + n) && may_meet(ar, leads, addr, other)) hit.push_back(x + n);
        }
    });
    for (const Key x : hit) blurred.insert(x, {1, 0});
}

void State::set(const Arena& ar, Origin origin, Key k, E v) {
    if (k < NREG) {
        r[k] = v;
    } else {
        const Node n = ar.node(v);
        const bool untouched = !origin.routine && n.op == Op::Init && n.a == k;
        if (untouched) {
            blurred.erase(k);
            mem.erase(k);
        } else {
            set(ar, origin, k, 0, content_of(ar, k, v));
        }
    }
}

void State::set(const Arena&, Origin origin, Key k, int size, Content c) {
    if (!blurred.empty()) blurred.erase(k, size);
    if (origin.routine && c == Content{static_cast<uint32_t>(Op::In), *origin.routine}) {
        mem.erase(k, size);
    } else {
        mem.put(k, size, c);
    }
}

std::optional<uint16_t> State::bank(const Arena& ar) const {
    const auto lo = ar.as_const(r[reg::BANK_LO]), hi = ar.as_const(r[reg::BANK_HI]);
    if (!lo || !hi) return std::nullopt;
    return ar.rom->effective_bank(static_cast<uint8_t>(*lo), static_cast<uint8_t>(*hi));
}

void State::set_bank(Arena& ar, uint16_t bank) {
    const auto [lo, hi] = ar.rom->bank_regs(bank);
    r[reg::BANK_LO] = ar.k(lo);
    r[reg::BANK_HI] = ar.k(hi);
}

std::vector<Key> Banks::alike(Key k) const {
    if (!switched(k)) return {k};
    const uint16_t a = static_cast<uint16_t>(k);
    std::vector<Key> out{k};
    if (!selected(k)) {
        out.push_back(any(k));
        return out;
    }
    const uint8_t count = a < 0xC000 ? cart : work;
    for (uint8_t b = 0; b < count; b++) out.push_back(mem_key(b, a));
    return out;
}

Key State::key_of(Arena& ar, const Leads& leads, bool cgb, std::optional<uint8_t> wram_bank, uint16_t a,
                  const std::function<E(Key)>& at) const {
    a = ar.rom->first_address(a);
    const auto select = [&](E e, uint16_t mask) {
        const auto v = ar.number(e);
        return static_cast<uint8_t>(v ? *v & mask : Banks::ANY);
    };
    uint8_t bank = 0;
    if (a >= 0xA000 && a < 0xC000 && leads.banks.cart != 0) {
        const Rom& rom = *ar.rom;
        const auto mode = ar.as_const(r[reg::BANK_MODE]);
        const auto chosen = ar.as_const(r[reg::RAM_BANK]);
        const uint16_t mask = static_cast<uint16_t>(leads.banks.cart - 1);
        if (rom.mbc == Mbc::Mbc1 && mode && (*mode & 1) == 0) {
            bank = 0;
        } else if (rom.mbc == Mbc::Mbc1 && !mode) {
            bank = chosen && (*chosen & mask) == 0 ? uint8_t{0} : Banks::ANY;
        } else if (chosen && rom.has_clock() && (*chosen & 0x0F) >= 8) {
            bank = static_cast<uint8_t>(*chosen & 0x0F);
        } else {
            bank = select(r[reg::RAM_BANK], mask);
        }
    } else if (cgb && a >= 0x8000 && a < 0xA000) {
        bank = select(at(mem_key(0, 0xFF4F)), 1);
    } else if (cgb && a >= 0xD000 && a < 0xE000) {
        bank = wram_bank ? *wram_bank : std::max<uint8_t>(select(at(mem_key(0, 0xFF70)), 7), 1);
    }
    return mem_key(bank, a);
}

Key State::cell_at(Env& env, uint16_t a) const {
    return key_of(env.ar, env.leads, env.cgb, env.wram_bank, a, [&](Key k) {
        const E v = cell(env, k);
        return is_blurred(env.leads, k) ? env.ar.sym(Op::Vol, v, k, env.now()) : v;
    });
}

void State::blur(const Leads& leads, const PMap& cells) {
    blurred.overlay(cells);
    if (leads.banks.cart == 0 && leads.banks.work == 0) return;
    cells.each([&](Key k, int size, Content c) {
        if (leads.banks.selected(k)) blurred.put(Banks::known(k), size, c);
    });
}

void State::meet(const Leads& leads, Key k, const std::function<void(Key)>& each) {
    if (!leads.banks.switched(k)) return;
    const Key any = leads.banks.any(k), known = Banks::known(k);
    if (k == any) {
        // It can be any of them.
        for (const Key x : leads.banks.alike(k)) {
            if (x != k) each(x);
        }
        blurred.insert(known, {1, 0});
        return;
    }
    // The selected one can be this one.
    each(any);
    mem.erase(any);
    blurred.insert(any, {1, 0});
    if (!blurred.contains(known)) return;
    // From now on this one is not like the others.
    blurred.erase(known);
    for (const Key x : leads.banks.alike(any)) {
        if (x == any || x == k) continue;
        each(x);
        blurred.insert(x, {1, 0});
    }
}

void State::meet(const Leads& leads, Key k, int size) {
    const Banks& banks = leads.banks;
    banks.parts(k, size, [&](Key at, int n) {
        const Key any = banks.any(at), known = Banks::known(at);
        if (at == any) {
            blurred.put(known, n, {1, 0});
            return;
        }
        mem.erase(any, n);
        blurred.put(any, n, {1, 0});
        std::vector<std::pair<Key, int>> unlike;
        blurred.within(known, n, [&](Key x, int part, PMap::Maybe c) {
            if (c) unlike.emplace_back(x, part);
        });
        for (const auto& [x, part] : unlike) {
            blurred.erase(x, part);
            for (const Key other : banks.alike(banks.any(x))) {
                if (other != banks.any(x) && other >> 16 != at >> 16) blurred.put(other, part, {1, 0});
            }
        }
    });
}

PMap without_switches(const Banks& banks, uint16_t a, const PMap& mem, PMap blurred) {
    if (!banks.switched(a)) return blurred;
    const auto [first, size] = Banks::area(a);
    PMap stored;
    const auto note = [&, first = first, size = size](const PMap& m, uint8_t bank) {
        m.within(mem_key(bank, first), size, [&](Key k, int n, PMap::Maybe c) {
            if (c) stored.put(banks.any(k), n, {1, 0});
        });
    };
    for (uint8_t bank = 0; bank < (a < 0xC000 ? banks.cart : banks.work); bank++) {
        note(mem, bank);
        note(blurred, bank);
    }
    note(blurred, Banks::KNOWN);
    blurred.erase(mem_key(Banks::ANY, first), size);
    blurred.overlay(stored);
    return blurred;
}

void State::switch_bank(const Arena& ar, const Leads& leads, uint16_t a, const std::function<void(Key)>& each) {
    if (!leads.banks.switched(a)) return;
    const auto [first, size] = Banks::area(a);
    const Key area = mem_key(Banks::ANY, first);
    blurred.within(area, size, [&](Key k, int n, PMap::Maybe unknown) {
        for (Key i = 0; !unknown && i < Key{1} << n; i++) each(k + i);
    });
    mem.erase(area, size);
    blurred.put(area, size, {1, 0});
    std::vector<Key> gone;
    mem.upper().each([&](Key k, int n, Content) {
        for (Key i = 0; i < Key{1} << n; i++) {
            if (!is_loose(ar, k + i)) continue;
            const PMap* cells = leads.of((k + i) & ~SYM);
            bool here = cells == nullptr;
            if (cells) cells->within(area, size, [&](Key, int, PMap::Maybe c) { here = here || c; });
            if (here) gone.push_back(k + i);
        }
    });
    for (const Key k : gone) {
        each(k);
        mem.erase(k);
        blurred.erase(k);
        // It is still in the bank that was selected then.
        if (const PMap* cells = leads.to.get(k & ~SYM)) blur(leads, *cells);
    }
}

uint8_t State::arriving(Env& env) const {
    const Node on = env.ar.node(r[reg::IME]);
    return (on.op == Op::Const ? on.a == 0 : on.op == Op::In && !env.ime_on_entry) ? uint8_t{0} : enabled(env);
}

uint16_t State::exposure(Env& env) const {
    const Node on = env.ar.node(r[reg::IME]);
    if (on.op == Op::Const && on.a == 0) return 0;
    const uint8_t who = enabled(env) | ON;
    return static_cast<uint16_t>(on.op == Op::In ? who << 8 : who);
}

uint8_t State::enabled(Env& env) const {
    constexpr Key IE = mem_key(0, 0xFFFF);
    if (env.handlers.writers.contains(IE) || is_blurred(env.leads, IE) || may_be_hit(env.ar, env.leads, IE)) return env.handlers.enabled;
    const auto enabled = env.ar.number(cell(env, IE));
    return enabled ? static_cast<uint8_t>(*enabled & 0x1F) : env.handlers.enabled;
}

void State::stop_expecting(Env& env, uint8_t gone) {
    if (gone == 0) return;
    for (size_t n = 0; n < env.handlers.cells.size(); n++) {
        if ((gone >> n & 1) != 0) blur(env.leads, env.handlers.cells[n]);
    }
    if (env.handlers.behind.empty()) return;
    std::vector<Key> hit;
    mem.upper().each([&](Key k, int size, Content) {
        for (Key i = 0; i < Key{1} << size; i++) {
            const uint8_t* who = env.handlers.behind.get((k + i) & ~SYM);
            if (who && (*who & gone) != 0) hit.push_back(k + i);
        }
    });
    for (const Key k : hit) blurred.insert(k, {1, 0});
}

void State::after_interrupts(Env& env, uint8_t mask) {
    uint32_t changed = 0;
    for (size_t n = 0; n < env.handlers.registers.size(); n++) {
        if ((mask >> n & 1) != 0) changed |= env.handlers.registers[n];
    }
    for (Key x = 0; x < reg::SP; x++) {
        if ((changed >> x & 1) != 0) r[x] = env.ar.eval(env.ar.sym(Op::Vol, env.ar.eval(r[x]), x, env.now()));
    }
}

/// Whether what is stored at one of these addresses can be something else when it is read:
/// in ROM, in a register that does not give it back, where there is no RAM, or in video memory,
/// which the screen can block. If the address could be anywhere, that says nothing about it.
/// Pointers to objects can often be zero as well, but then a program does not use them. So ROM
/// only counts if there is nothing else.
bool can_lose(const Rom& rom, const Ranges& reach, bool cgb) {
    if (reach.empty() || reach.size() == 0x10000) return false;
    if (reach.max() < 0x8000) return true;
    const auto& runs = reach.runs();
    const uint32_t end = rom.has_ram ? 0xA000 : 0xC000;
    if (std::any_of(runs.begin(), runs.end(), [&](const auto& r) { return r.first < end && r.last >= 0x8000; })) return true;
    // From there to the sprite table there is only RAM.
    for (uint32_t a = 0xFE00; a <= 0xFFFF; a++) {
        if (reach.contains(static_cast<uint16_t>(a)) && !reads_back(rom, static_cast<uint16_t>(a), cgb)) return true;
    }
    return false;
}

bool can_hold_stack(const Rom& rom, uint16_t a, bool cgb) {
    // Below that there is ROM, and video memory, which the screen can block.
    return a >= 0xA000 && reads_back(rom, a, cgb) && !rom.keeps_half(a);
}

bool can_halve(const Rom& rom, const Ranges& reach) {
    // Like above, an address that could be anywhere says nothing.
    if (rom.mbc != Mbc::Mbc2 || reach.size() == 0x10000) return false;
    return std::any_of(reach.runs().begin(), reach.runs().end(), [](const auto& r) { return r.first < 0xC000 && r.last >= 0xA000; });
}

E half_kept(Arena& ar, E v, E open) {
    const E low = ar.make(Op::And, v, ar.k(0x0F));
    const E high = ar.make(Op::And, open, ar.k(0xF0));
    return ar.make(Op::Or, low, high);
}

bool State::unsure(Env& env, Key k) const {
    const uint8_t who = env.handlers.write(env.leads.banks, k);
    return env.log.astray || is_blurred(env.leads, k) || (who != 0 && (who & arriving(env)) != 0) || may_be_hit(env.ar, env.leads, k);
}

E State::read8(Env& env, E addr) const {
    std::optional<E> whole;
    return read(env, addr, whole);
}

E State::read(Env& env, E addr, std::optional<E>& whole) const {
    Arena& ar = env.ar;
    // What the code sees of the words that it is storing.
    const auto looks = [&](Key k) {
        if (!env.executing && !env.log.writes.empty())
            env.log.between.looks.emplace_back(static_cast<uint32_t>(env.log.writes.size()), k);
    };
    auto known = ar.as_const(addr);
    if (!known) {
        if (const Pointer* p = env.pointers.get({env.scope, addr})) known = p->only;
        if (known) env.log.settled.push_back({env.at, addr, false});
    }
    if (!known) {
        look(env, SYM | addr);
        looks(SYM | addr);
        // What was stored there may not be what is read there. A store through another
        // pointer can change it, and so can an interrupt handler.
        const uint8_t* who = env.handlers.behind.get(addr);
        const bool lost =
            env.leads.fleeting.contains(addr) || (!blurred.empty() && blurred.contains(SYM | addr)) || (who && (*who & arriving(env)) != 0);
        const auto from_there = [&] {
            const E tree = ar.make_load(addr, bank_expr(ar), env.now());
            env.log.loads.push_back({tree, addr, mem, blurred});
            return tree;
        };
        if (const auto c = mem.get(SYM | addr); c && !lost) {
            const E v = tree_of(ar, SYM | addr, *c);
            return env.leads.halved.contains(addr) ? half_kept(ar, v, from_there()) : v;
        }
        const auto [base, off] = ar.base_offset(addr);
        if (base && env.origin.routine) {
            const uint32_t f = *env.origin.routine;
            if (ar.node(*base) == Node{Op::In, f, reg::SP, 0} && off < 0x8000) {
                env.log.touched_return = env.at;
                const E ret = ar.sym(Op::In, f, KEY_RET, 0);
                if (off == 0) return ar.make(Op::Lo, ret);
                if (off == 1) return ar.make(Op::Hi, ret);
            }
        }
        if (!env.executing) {
            auto& last = env.log.between.last_read;
            const bool quiet = !who || (*who & arriving(env)) == 0;
            const uint32_t now = env.now();
            if (quiet && last && ar.follows(last->first, addr)) {
                env.log.between.whole.push_back({SYM | last->first, {last->second, now}});
            } else if (quiet && last && ar.follows(addr, last->first)) {
                env.log.between.whole.push_back({SYM | addr, {now, last->second}});
            }
            last = quiet ? std::optional(std::pair(addr, now)) : std::nullopt;
        }
        return from_there();
    }
    const uint16_t a = *known;
    if (a < 0x8000) {
        // The bank only matters for the part of the ROM that is switched.
        const E bank = in_switchable(a) ? bank_expr(ar) : ar.k(0);
        return ar.make_load(addr, bank, env.at);
    }
    if (changes_by_itself(a, env.cgb) || !ar.rom->has_cell(a)) return ar.sym(Op::Hw, a, env.now(), 0);
    if (a < 0xA000) {
        env.log.reads.push_back(cell_at(env, a));
        return ar.make_load(addr, bank_expr(ar), env.now());
    }
    // The clock of the cartridge, and RAM that is switched off.
    const Key k = cell_at(env, a);
    const bool in_cartridge = a >= 0xA000 && a < 0xC000;
    const auto on = ar.as_const(r[reg::RAM_ON]);
    if (in_cartridge && ((ar.rom->mbc != Mbc::None && on && (*on & 0x0F) != 0x0A) ||
                         (env.leads.banks.switched(k) && !env.leads.banks.selected(k) && k >> 16 >= (MEM >> 16 | 8) &&
                          ar.rom->has_clock()))) {
        return ar.make_load(addr, bank_expr(ar), env.now());
    }
    env.log.reads.push_back(k);
    looks(k);
    const bool changed = unsure(env, k);
    const E v = cell(env, k);
    // A cell that was stored through a pointer can be this one.
    const E now = changed ? ar.sym(Op::Vol, v, k, env.now()) : v;
    if (ar.rom->keeps_half(a)) {
        whole = now;
        return half_kept(ar, now, ar.sym(Op::Hw, a, env.now(), 0));
    }
    // What was read from the cell next to it can still be there. Then both are one word.
    for (const Key other : {k - 1, k + 1}) {
        const auto c = changed && !env.executing ? mem.get(other) : std::nullopt;
        const Node n = c && c->kind == 0 ? ar.node(c->id) : Node{};
        if (n.op != Op::Vol || n.b != other || unsure(env, other)) continue;
        if (other < k) env.log.between.whole.push_back({other, {n.c, env.now()}});
        else env.log.between.whole.push_back({k, {env.now(), n.c}});
    }
    const uint8_t ones = unused_bits(a, env.cgb);
    return ones == 0 ? now : ar.bin(Op::Or, now, ar.k(ones));
}

E State::load(Env& env, E addr) {
    std::optional<E> whole;
    const E v = read(env, addr, whole), held = whole.value_or(v);
    const Node n = env.ar.node(held);
    if (n.op != Op::Vol || !is_mem(n.b) || (env.leads.banks.switched(n.b) && !env.leads.banks.selected(n.b)) ||
        n.c == SOMEWHERE || env.ar.at_of(n.c) != env.at)
        return v;
    if ((env.handlers.write(env.leads.banks, n.b) & arriving(env)) != 0 || may_be_hit(env.ar, env.leads, n.b)) return v;
    touch(env, n.b);
    blurred.erase(n.b);
    mem.insert(n.b, {0, held});
    return v;
}

void State::store(Env& env, E addr, E v) {
    v = within_limits(env.ar, v, env.at, MEM);
    auto known = env.ar.as_const(addr);
    if (!known) {
        if (const Pointer* p = env.pointers.get({env.scope, addr})) known = p->only;
        if (known) env.log.settled.push_back({env.at, addr, true});
    }
    if (!known) {
        if (!env.ar.is_stack_addr(addr)) {
            env.log.wild.emplace_back(env.at, addr);
            env.log.wild_values.emplace_back(addr, v);
            env.log.astray |= env.ar.is_from_run(addr);
            if (!env.executing) {
                env.log.between.wild_exposed.resize(env.log.wild_values.size());
                env.log.between.wild_exposed.back() = exposure(env);
            }
        }
        if (!env.ar.is_stack_addr(addr)) {
            blur_others(env.ar, env.leads, addr, mem);
        } else {
            const auto [base, off] = env.ar.base_offset(addr);
            const Node b = env.ar.node(*base);
            if (b.op != Op::In) env.log.pushed.emplace_back(env.at, addr);
            if (env.origin.routine) {
                const bool own = b == Node{Op::In, *env.origin.routine, reg::SP, 0};
                // Where paths with different stacks meet, it is at least somewhere on it.
                const int at = own ? static_cast<int16_t>(off) : -1;
                env.log.stack.add(at, at);
            }
        }
        touch(env, SYM | addr);
        set(env.ar, env.origin, SYM | addr, v);
        return;
    }
    const uint16_t a = *known;
    if (a < 0x8000) {
        write_mbc(env, a, v);
        return;
    }
    const Key k = cell_at(env, a), any = env.leads.banks.any(k);
    env.log.writes.emplace_back(k, v);
    if (!env.executing) {
        if (std::exchange(env.log.between.stored_at, env.at) == env.at) env.log.between.exposed.back() = 0;
        env.log.between.exposed.push_back(0);
    }
    if (env.leads.all.contains(any)) {
        for (const Key x : separate(env.ar, env.leads, [any](const PMap& cells) { return cells.contains(any); }))
            touch(env, x);
    }
    const auto changes = [&](Key x) { touch(env, x); };
    if (any != k || env.leads.banks.selected(k)) meet(env.leads, k, changes);
    touch(env, k);
    const auto on = env.ar.as_const(r[reg::RAM_ON]);
    if (a >= 0xA000 && a < 0xC000 && env.ar.rom->mbc != Mbc::None && on && (*on & 0x0F) != 0x0A) {
        // The RAM seems to be off. Then it keeps what it had, whatever that is.
        v = env.ar.make_load(addr, bank_expr(env.ar), env.now());
    }
    constexpr Key IE = mem_key(0, 0xFFFF), SVBK = mem_key(0, 0xFF70);
    const uint8_t before = k == IE ? arriving(env) : uint8_t{0};
    bool switches = k == SVBK && env.leads.banks.work != 0;
    if (switches) {
        switches = selected_work_bank(env.ar, cell(env, k)) != selected_work_bank(env.ar, v);
        env.log.left_bank |= switches && env.leads.banks.selected(cell_at(env, 0xD000));
    }
    set(env.ar, env.origin, k, v);
    if (k == IE) stop_expecting(env, before & ~arriving(env));
    if (switches) switch_bank(env.ar, env.leads, 0xD000, changes);
    if (!env.executing) env.log.between.exposed.back() = exposure(env);
}

void State::write_mbc(Env& env, uint16_t a, E v) {
    v = env.ar.eval(v);
    const Rom& rom = *env.ar.rom;
    const int page = a >> 12;
    uint32_t to;
    const auto changes = [&](Key x) { touch(env, x); };
    // Registers that decide which RAM there is, or whether there is any.
    const bool ram_off_and_on = rom.mbc == Mbc::Mbc2 ? page < 4 && (a & 0x100) == 0 : rom.mbc != Mbc::None && page < 2;
    if (ram_off_and_on) {
        r[reg::RAM_ON] = v;
        return;
    }
    const auto select = [&](uint32_t which) {
        const Key before = env.leads.banks.cart != 0 ? cell_at(env, 0xA000) : 0;
        const E old = std::exchange(r[which], v);
        if (old == v || env.leads.banks.cart == 0) return;
        const Key now = cell_at(env, 0xA000);
        if (now != before || env.leads.banks.selected(now)) switch_bank(env.ar, env.leads, 0xA000, changes);
        env.log.left_bank |= env.leads.banks.selected(before);
    };
    switch (rom.mbc) {
        case Mbc::Mbc1:
            if (page == 2 || page == 3) {
                to = reg::BANK_LO;
            } else if (page == 4 || page == 5) {
                select(reg::RAM_BANK);
                to = reg::BANK_HI;
            } else {
                select(reg::BANK_MODE);
                return;
            }
            break;
        case Mbc::Mbc2:
            if (page > 3 || (a & 0x100) == 0) return;
            to = reg::BANK_LO;
            break;
        case Mbc::Mbc3:
            if (page < 2 || page > 5) return;
            to = page < 4 ? reg::BANK_LO : reg::RAM_BANK;
            break;
        case Mbc::Mbc5:
            if (page < 2 || page > 5) return;
            to = page == 2 ? reg::BANK_LO : page == 3 ? reg::BANK_HI : reg::RAM_BANK;
            break;
        default: return;
    }
    if (to == reg::RAM_BANK) select(to);
    else if (to != reg::BANK_HI || rom.has_high_bank()) r[to] = v;
}

E State::pair(Arena& ar, int i) const {
    if (i == 3) return r[reg::SP];
    const uint32_t h = R16[static_cast<size_t>(i)];
    return ar.make(Op::Concat, r[h], r[h + 1]);
}

E State::value(Arena& ar, int i) {
    const E v = ar.eval(pair(ar, i));
    set_pair(ar, i, v);
    return v;
}

void State::set_pair(Arena& ar, int i, E v) {
    if (i == 3) {
        r[reg::SP] = v;
        return;
    }
    const uint32_t h = R16[static_cast<size_t>(i)];
    const E hi = ar.make(Op::Hi, v);
    const E lo = ar.make(Op::Lo, v);
    r[h] = hi;
    r[h + 1] = lo;
}

E State::r8(Env& env, int i) {
    if (i != AT_HL) return r[R8[static_cast<size_t>(i)]];
    const E addr = value(env.ar, 2);
    return load(env, addr);
}

void State::set_r8(Env& env, int i, E v) {
    if (i != AT_HL) {
        r[R8[static_cast<size_t>(i)]] = v;
    } else {
        write8(env, value(env.ar, 2), v);
    }
}

void State::push(Env& env, E hi, E lo) {
    Arena& ar = env.ar;
    const E top = ar.eval(offset(ar, r[reg::SP], 0xFFFF));
    const E below = ar.eval(offset(ar, r[reg::SP], 0xFFFE));
    store(env, top, hi);
    store(env, below, lo);
    r[reg::SP] = below;
}

E State::top(Env& env) const {
    const E above = env.ar.eval(offset(env.ar, r[reg::SP], 1));
    // A program that overwrote its own return addresses would not get far.
    const bool astray = std::exchange(env.log.astray, false);
    const E lo = read8(env, r[reg::SP]);
    const E hi = read8(env, above);
    env.log.astray = astray;
    return env.ar.make(Op::Concat, hi, lo);
}

E State::pop(Env& env) {
    const E v = top(env);
    for (int n = 0; n < 2; n++) {
        const E sp = r[reg::SP];
        if (const auto a = env.ar.as_const(sp)) {
            if (*a >= 0x8000) {
                touch(env, cell_at(env, *a));
                mem.erase(cell_at(env, *a));
            }
        } else {
            touch(env, SYM | sp);
            mem.erase(SYM | sp);
        }
        r[reg::SP] = env.ar.eval(offset(env.ar, sp, 1));
    }
    return v;
}

void State::set_flags(Arena& ar, E z, uint16_t n, E h, E c) {
    r[reg::FZ] = z;
    r[reg::FN] = ar.k(n);
    r[reg::FH] = h;
    r[reg::FC] = c;
}

void State::alu(Arena& ar, int y, E v) {
    const E a = r[reg::A];
    const E zero = ar.k(0);
    const E one = ar.k(1);
    const bool with_carry = y == 1 || y == 3;
    const E carry = with_carry ? r[reg::FC] : zero;
    E res, h = zero, c = zero;
    uint16_t n = 0;
    switch (y) {
        case 0: case 1:
            res = ar.make(Op::Add, a, v);
            if (with_carry) res = ar.make(Op::Add, res, carry);
            h = ar.make(Op::HalfAdd, a, v, carry);
            c = ar.make(Op::CarryAdd, a, v, carry);
            break;
        case 2: case 3: case 7:
            res = ar.make(Op::Sub, a, v);
            if (with_carry) res = ar.make(Op::Sub, res, carry);
            n = 1;
            h = ar.make(Op::HalfBorrow, a, v, carry);
            c = ar.make(Op::Borrow, a, v, carry);
            break;
        case 4:
            res = ar.make(Op::And, a, v);
            h = one;
            break;
        case 5: res = ar.make(Op::Xor, a, v); break;
        default: res = ar.make(Op::Or, a, v); break;
    }
    const E z = ar.make(Op::IsZero, res);
    set_flags(ar, z, n, h, c);
    if (y != 7) r[reg::A] = res;
}

E State::shift(Arena& ar, int y, E v) {
    const E zero = ar.k(0);
    // The bit that drops out: the top one when shifting left.
    const bool left = y == 0 || y == 2 || y == 4;
    const E c = y == 6 ? zero : ar.make(Op::Bit, v, ar.k(left ? 7 : 0));
    static constexpr std::array<Op, 8> OPS = {Op::Rlc, Op::Rrc, Op::Rl, Op::Rr, Op::Shl, Op::Sra, Op::Swap, Op::Shr};
    const Op op = OPS[static_cast<size_t>(y)];
    const E res = arity(op) == 2 ? ar.make(op, v, r[reg::FC]) : ar.make(op, v);
    const E z = ar.make(Op::IsZero, res);
    set_flags(ar, z, 0, zero, c);
    return res;
}

std::pair<E, bool> State::condition(Arena& ar, Cond c) {
    const uint32_t flag = c == Cond::Nz || c == Cond::Z ? reg::FZ : reg::FC;
    r[flag] = ar.eval(r[flag]);
    return {ar.truth(r[flag]), c == Cond::Z || c == Cond::C};
}

E State::flags_byte(Arena& ar) const {
    const E hi = ar.make(Op::Pair, r[reg::FZ], r[reg::FN]);
    const E lo = ar.make(Op::Pair, r[reg::FH], r[reg::FC]);
    return ar.make(Op::PackF, hi, lo);
}

void State::exec_cb(Env& env, const Instr& i) {
    Arena& ar = env.ar;
    const int y = i.op >> 3 & 7, z = i.op & 7;
    const E v = r8(env, z);
    switch (i.op >> 6) {
        case 0: set_r8(env, z, shift(ar, y, v)); break;
        case 1: {
            const E bit = ar.make(Op::Bit, v, ar.k(static_cast<uint16_t>(y)));
            r[reg::FZ] = ar.make(Op::NotB, bit);
            r[reg::FN] = ar.k(0);
            r[reg::FH] = ar.k(1);
            break;
        }
        case 2: set_r8(env, z, ar.make(Op::And, v, ar.k(static_cast<uint16_t>(~(1u << y) & 0xFF)))); break;
        default: set_r8(env, z, ar.make(Op::Or, v, ar.k(static_cast<uint16_t>(1u << y)))); break;
    }
}

void State::exec_plain(Env& env, const Instr& i) {
    using namespace reg;
    Arena& ar = env.ar;
    const int y = i.op >> 3 & 7, z = i.op & 7, p = i.op >> 4 & 3;
    const gblanes::E imm = env.operand ? *env.operand : ar.k(i.imm);
    switch (i.op) {
        case 0x00: case 0x10: return;
        case 0x76:
            env.log.halts.push_back(r);
            if (arriving(env) != 0) env.log.cut();
            after_interrupts(env, arriving(env));
            return;
        case 0x01: case 0x11: case 0x21: case 0x31: set_pair(ar, p, imm); return;
        case 0x02: case 0x12: write8(env, value(ar, p), r[A]); return;
        case 0x0A: case 0x1A: {
            const auto addr = value(ar, p);
            r[A] = load(env, addr);
            return;
        }
        case 0x22: case 0x32: case 0x2A: case 0x3A: {
            const auto hl = value(ar, 2);
            if (i.op & 8) {
                r[A] = load(env, hl);
            } else {
                write8(env, hl, r[A]);
            }
            set_pair(ar, 2, offset(ar, hl, i.op < 0x30 ? 1 : 0xFFFF));
            return;
        }
        case 0x03: case 0x13: case 0x23: case 0x33: case 0x0B: case 0x1B: case 0x2B: case 0x3B:
            set_pair(ar, p, offset(ar, pair(ar, p), i.op & 8 ? 0xFFFF : 1));
            return;
        case 0x08: {
            const auto lo = ar.make(Op::Lo, r[SP]);
            const auto hi = ar.make(Op::Hi, r[SP]);
            const auto to = ar.eval(imm);
            const auto above = ar.eval(offset(ar, imm, 1));
            write8(env, to, lo);
            write8(env, above, hi);
            return;
        }
        case 0x09: case 0x19: case 0x29: case 0x39: {
            const auto hl = pair(ar, 2);
            const auto v = pair(ar, p);
            const auto res = ar.make(Op::Add16, hl, v);
            r[FN] = ar.k(0);
            r[FH] = ar.make(Op::HalfAdd16, hl, v);
            r[FC] = ar.make(Op::CarryAdd16, hl, v);
            set_pair(ar, 2, res);
            return;
        }
        case 0x07: case 0x0F: case 0x17: case 0x1F:
            r[A] = shift(ar, y, r[A]);
            r[FZ] = ar.k(0);
            return;
        case 0x27: {
            const auto f = flags_byte(ar);
            const auto a = r[A];
            r[A] = ar.make(Op::Daa, a, f);
            r[FC] = ar.make(Op::DaaCarry, a, f);
            r[FZ] = ar.make(Op::IsZero, r[A]);
            r[FH] = ar.k(0);
            return;
        }
        case 0x2F:
            r[A] = ar.make(Op::Not, r[A]);
            r[FN] = r[FH] = ar.k(1);
            return;
        case 0x37: case 0x3F:
            r[FC] = y == 6 ? ar.k(1) : ar.make(Op::NotB, r[FC]);
            r[FN] = r[FH] = ar.k(0);
            return;
        case 0xC1: case 0xD1: case 0xE1: set_pair(ar, p, pop(env)); return;
        case 0xF1: {
            const auto v = pop(env);
            r[A] = ar.make(Op::Hi, v);
            const auto f = ar.make(Op::Lo, v);
            r[FZ] = ar.make(Op::Bit, f, ar.k(7));
            r[FN] = ar.make(Op::Bit, f, ar.k(6));
            r[FH] = ar.make(Op::Bit, f, ar.k(5));
            r[FC] = ar.make(Op::Bit, f, ar.k(4));
            return;
        }
        case 0xC5: case 0xD5: case 0xE5: {
            const uint32_t h = R16[static_cast<size_t>(p)];
            push(env, r[h], r[h + 1]);
            return;
        }
        case 0xF5: push(env, r[A], flags_byte(ar)); return;
        case 0xE0: case 0xF0: case 0xE2: case 0xF2: {
            const auto page = ar.k(0xFF);
            if (i.op & 2) r[C] = ar.eval(r[C]);
            const auto addr = ar.eval(ar.make(Op::Concat, page, i.op & 2 ? r[C] : imm));
            if (i.op < 0xF0) {
                write8(env, addr, r[A]);
            } else {
                r[A] = load(env, addr);
            }
            return;
        }
        case 0xEA: write8(env, ar.eval(imm), r[A]); return;
        case 0xFA: r[A] = load(env, ar.eval(imm)); return;
        case 0xE8: case 0xF8: {
            const auto sp = r[SP];
            auto res = offset(ar, sp, i.offset());
            if (env.operand) {
                // The same for a distance that is not known: a signed byte.
                const auto sign = ar.k(0x80), none = ar.k(0);
                const auto flipped = ar.make(Op::Xor, ar.make(Op::Lo, imm), sign);
                const auto wide = ar.make(Op::Concat, none, flipped);
                res = offset(ar, ar.make(Op::Add16, sp, wide), 0xFF80);
            }
            const auto low = ar.make(Op::Lo, sp);
            const auto zero = ar.k(0);
            const auto h = ar.make(Op::HalfAdd, low, imm, zero);
            const auto c = ar.make(Op::CarryAdd, low, imm, zero);
            set_flags(ar, zero, 0, h, c);
            set_pair(ar, i.op == 0xE8 ? 3 : 2, res);
            return;
        }
        case 0xF9: r[SP] = pair(ar, 2); return;
        case 0xF3: {
            const uint8_t before = arriving(env);
            r[IME] = ar.k(0);
            stop_expecting(env, before);
            return;
        }
        case 0xFB:
            r[IME] = ar.k(1);
            for (auto* exposed : {&env.log.between.exposed, &env.log.between.wild_exposed}) {
                if (!exposed->empty()) exposed->back() |= exposure(env);
            }
            env.log.between.last_read.reset();
            return;
        default: break;
    }
    if (i.op < 0x40 && (z == 4 || z == 5)) {
        const auto v = r8(env, y);
        const auto zero = ar.k(0);
        const auto one = ar.k(1);
        const auto res = ar.make(z == 4 ? Op::Add : Op::Sub, v, one);
        r[FZ] = ar.make(Op::IsZero, res);
        r[FN] = ar.k(z == 5);
        r[FH] = ar.make(z == 4 ? Op::HalfAdd : Op::HalfBorrow, v, one, zero);
        set_r8(env, y, res);
    } else if (i.op < 0x40 && z == 6) {
        set_r8(env, y, imm);
    } else if (i.op >= 0x40 && i.op < 0x80) {
        set_r8(env, y, r8(env, z));
    } else if (i.op >= 0x80 && i.op < 0xC0) {
        alu(ar, y, r8(env, z));
    } else if (i.op >= 0xC0 && z == 6) {
        alu(ar, y, imm);
    } else {
        throw std::logic_error(std::format("cannot execute opcode {:02X} here", i.op));
    }
}

void State::exec(Env& env, const Instr& i) {
    if (i.cb) {
        // Trees hardly grow here; the next instruction without a prefix cuts them
        // off if they are too large.
        exec_cb(env, i);
        return;
    }
    exec_plain(env, i);
    for (uint32_t n = 0; n < NREG; n++) {
        if (read_at_once(n)) r[n] = env.ar.eval(r[n]);
        r[n] = within_limits(env.ar, r[n], i.loc, n);
    }
}

}  // namespace gblanes
