// Check the analysis against reality: emulate a game with random input, note
// every ROM instruction it executes, and count those the analysis missed. Up to 15
// places where the game left the known code are listed. Also compare the register
// values the analysis is certain of with the real ones, the addresses that pointers
// can have with those they had, and the targets of computed jumps with where they went.
//
//     recall <rom> [million instructions] [time limit in seconds]
//
// The emulator is only good enough to get games running: instructions,
// interrupts, timer, LY/STAT timing, joypad, OAM DMA and banking. It shares the
// instruction decoder with the analyzer but none of its semantics.
//
// Setting the environment variable TRACE=bb:aaaa prints what led to the first
// execution of a location instead. WRONG=1 lists examples of wrong values, and of
// jumps with missing targets. OPEN=1 lists the instructions whose address is unknown,
// and why. WITNESSES=file writes where computed jumps went, for `gblanes --witnesses`.
// LISTING=folder also writes the files that `gblanes` writes, so that a large game
// does not have to be analyzed twice.
//
// SCRAMBLE=n checks what the listing leaves out of the results of routines: see `Scrambler`.

#define _CRT_SECURE_NO_WARNINGS

#include "analysis.hpp"
#include "liveness.hpp"
#include "output.hpp"

#include <algorithm>
#include <bit>
#include <bitset>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace gblanes;

namespace {

uint16_t u16(int v) { return static_cast<uint16_t>(v); }
uint8_t u8(int v) { return static_cast<uint8_t>(v); }

struct Cpu {
    /// B C D E H L, an unused slot for [HL], A.
    static constexpr int AT_HL = 6, A = 7;

    const Rom& rom;
    bool cgb;
    std::array<uint8_t, 8> r{};
    bool z = true, n = false, h = true, c = true;
    uint16_t sp = 0xFFFE, pc = 0x100;
    bool ime = false, halted = false;
    uint8_t lo = 1, hi = 0, ram_bank = 0;
    /// The cartridge's RAM is switched on, and an MBC1 selects RAM banks.
    bool ram_on = false, ram_mode = false;
    std::vector<uint8_t> ram = std::vector<uint8_t>(0x10000), sram = std::vector<uint8_t>(0x20000, 0xFF),
                         wram = std::vector<uint8_t>(0x8000), vram = std::vector<uint8_t>(0x4000);
    uint32_t dot = 0, div = 0xABCC;
    uint8_t keys = 0;
    uint32_t rng = 0x1234'5678;
    /// Stores that can be seen from outside, if someone wants to know: everything but work RAM and
    /// high RAM.
    std::vector<std::pair<uint16_t, uint8_t>>* seen = nullptr;

    Cpu(const Rom& image, bool color) : rom(image), cgb(color) {
        // What the boot ROM leaves behind, as in `State::at_reset`.
        if (cgb) {
            r = {0, 0, 0xFF, 0x56, 0, 0x0D, 0, 0x11};
            h = c = false;
        } else {
            r = {0, 0x13, 0, 0xD8, 1, 0x4D, 0, 1};
            h = c = image.data[0x14D] != 0;
        }
        ram[0xFF40] = 0x91;
        ram[0xFF47] = 0xFC;
    }

    uint16_t bank() const { return rom.effective_bank(lo, hi); }
    size_t vbank() const { return cgb ? ram[0xFF4F] & 1u : 0u; }
    size_t wbank() const { return cgb ? std::max(ram[0xFF70] & 7, 1) : 1; }
    bool screen_on() const { return (ram[0xFF40] & 0x80) != 0; }
    /// Where the cartridge's RAM has a cell, or nothing if there is none now.
    std::optional<size_t> cart_ram(uint16_t a) const {
        if (!rom.has_ram || (rom.mbc != Mbc::None && !ram_on)) return std::nullopt;
        if (rom.mbc == Mbc::Mbc2) return a & 0x1FFu;
        if (rom.has_clock() && (ram_bank & 0x0F) >= 8) return std::nullopt;
        const size_t banks = std::max<size_t>(rom.ram_banks, 1), bank = rom.mbc == Mbc::Mbc1 && !ram_mode ? 0 : ram_bank;
        return bank % banks * 0x2000 + a - 0xA000;
    }

    uint8_t read(uint16_t a) const {
        if (a < 0x4000) return rom.byte(a);
        if (a < 0x8000) return rom.byte(loc(bank(), a));
        if (a < 0xA000) return vram[vbank() * 0x2000 + a - 0x8000];
        if (a < 0xC000) {
            // Nothing drives the upper lines of an MBC2. They are 1 in most cases, but the analysis
            // must not claim that.
            const auto cell = cart_ram(a);
            return cell ? u8(sram[*cell] | (rom.mbc == Mbc::Mbc2 ? 0xF0 : 0)) : uint8_t{0xFF};
        }
        if (a < 0xD000) return wram[a - 0xC000];
        if (a < 0xE000) return wram[wbank() * 0x1000 + a - 0xD000];
        if (a < 0xFE00) return read(u16(a - 0x2000));
        switch (a) {
            case 0xFF00: {
                const uint8_t sel = ram[a];
                int v = 0x0F;
                if ((sel & 0x10) == 0) v &= ~(keys & 15);
                if ((sel & 0x20) == 0) v &= ~(keys >> 4);
                return u8(0xC0 | (sel & 0x30) | (v & 15));
            }
            case 0xFF02: return ram[a] & 0x7F;
            case 0xFF04: return u8(div >> 8);
            case 0xFF44: return screen_on() ? u8(dot / 456) : 0;
            case 0xFF41: {
                const uint32_t ly = dot / 456, x = dot % 456;
                const int mode = !screen_on() ? 0 : ly >= 144 ? 1 : x < 80 ? 2 : x < 252 ? 3 : 0;
                return u8(0x80 | (ram[a] & 0x78) | (u8(ly) == ram[0xFF45]) << 2 | mode);
            }
            // Bits that do not exist are 1.
            default: return u8(ram[a] | unused_bits(a, cgb));
        }
    }

    void write_mbc(uint16_t a, uint8_t v) {
        const int page = a >> 12;
        if (rom.mbc == Mbc::Mbc2 ? page < 4 && (a & 0x100) == 0 : page < 2) ram_on = (v & 0x0F) == 0x0A;
        switch (rom.mbc) {
            case Mbc::None: break;
            case Mbc::Mbc1:
                if (page >= 6) ram_mode = v & 1;
                if (page == 2 || page == 3) lo = v;
                if (page == 4 || page == 5) hi = v, ram_bank = v & 3;
                break;
            case Mbc::Mbc2:
                if (page < 4 && a & 0x100) lo = v;
                break;
            case Mbc::Mbc3:
                if (page == 2 || page == 3) lo = v;
                if (page == 4 || page == 5) ram_bank = v;
                break;
            case Mbc::Mbc5:
                if (page == 2) lo = v;
                if (page == 3) hi = v;
                if (page == 4 || page == 5) ram_bank = v;
                break;
        }
    }

    void write(uint16_t a, uint8_t v) {
        if (seen && (a < 0xC000 || a == 0xFFFF || (a >= 0xFE00 && a < 0xFF80))) seen->emplace_back(a, v);
        if (a < 0x8000) return write_mbc(a, v);
        if (a < 0xA000) return void(vram[vbank() * 0x2000 + a - 0x8000] = v);
        if (a < 0xC000) {
            if (const auto cell = cart_ram(a)) sram[*cell] = v;
            return;
        }
        if (a < 0xD000) return void(wram[a - 0xC000] = v);
        if (a < 0xE000) return void(wram[wbank() * 0x1000 + a - 0xD000] = v);
        if (a < 0xFE00) return write(u16(a - 0x2000), v);
        if (a == 0xFF04) return void(div = 0);
        ram[a] = v;
        if (a == 0xFF46) {
            // The copy never sees high RAM: the highest pages are those of work RAM, too, and give $FF on
            // a Color.
            const unsigned page = v >= 0xE0 ? v - 0x20u : v;
            for (int k = 0; k < 0xA0; k++) {
                ram[0xFE00 + k] = cgb && page != v ? 0xFF : read(u16(page << 8 | k));
                if (seen) seen->emplace_back(u16(0xFE00 + k), ram[0xFE00 + k]);
            }
        } else if (a == 0xFF02 && (v & 0x81) == 0x81) {
            // A transfer clocked by this side finishes at once, receiving $FF.
            ram[0xFF01] = 0xFF;
            ram[0xFF0F] |= 8;
            ram[a] = v & 0x7F;
        }
    }

    void tick(uint32_t cycles) {
        const uint32_t t = cycles * 4, was = div;
        div = (div + t) & 0xFFFF;
        if (ram[0xFF07] & 4) {
            static constexpr uint32_t PERIODS[] = {1024, 16, 64, 256};
            const uint32_t period = PERIODS[ram[0xFF07] & 3];
            for (uint32_t k = was / period; k < (was + t) / period; k++) {
                if (++ram[0xFF05] == 0) {
                    ram[0xFF0F] |= 4;
                    ram[0xFF05] = ram[0xFF06];
                }
            }
        }
        if (!screen_on()) {
            dot = 0;
            return;
        }
        const uint32_t l0 = dot / 456, x0 = dot % 456;
        dot = (dot + t) % (456 * 154);
        const uint32_t l1 = dot / 456, x1 = dot % 456;
        const uint8_t stat = ram[0xFF41];
        if (l1 != l0) {
            if (l1 == 144) {
                ram[0xFF0F] |= 1;
                if (stat & 0x10) ram[0xFF0F] |= 2;
                // New buttons every few frames, held for a while.
                rng ^= rng << 13;
                rng ^= rng >> 17;
                rng ^= rng << 5;
                if ((rng & 7) == 0) keys = (rng & 8) == 0 ? 0 : u8(1 << (rng >> 8 & 7));
            }
            if (u8(l1) == ram[0xFF45] && stat & 0x40) ram[0xFF0F] |= 2;
            if (l1 < 144 && stat & 0x20) ram[0xFF0F] |= 2;
        }
        if (l1 < 144 && stat & 0x08 && x1 >= 252 && (x0 < 252 || l0 != l1)) ram[0xFF0F] |= 2;
    }

    uint16_t pair(int p) const { return p == 3 ? sp : u16(r[p * 2] << 8 | r[p * 2 + 1]); }
    void set_pair(int p, uint16_t v) {
        if (p == 3) {
            sp = v;
        } else {
            r[p * 2] = u8(v >> 8);
            r[p * 2 + 1] = u8(v);
        }
    }
    uint16_t hl() const { return pair(2); }
    uint8_t get(int i) const { return i == AT_HL ? read(hl()) : r[i]; }
    void put(int i, uint8_t v) {
        if (i == AT_HL) {
            write(hl(), v);
        } else {
            r[i] = v;
        }
    }
    void push(uint16_t v) {
        sp = u16(sp - 2);
        write(sp, u8(v));
        write(u16(sp + 1), u8(v >> 8));
    }
    uint16_t top() const { return u16(read(sp) | read(u16(sp + 1)) << 8); }
    uint16_t pop() {
        const uint16_t v = top();
        sp = u16(sp + 2);
        return v;
    }
    bool test(Cond k) const {
        switch (k) {
            case Cond::Nz: return !z;
            case Cond::Z: return z;
            case Cond::Nc: return !c;
            default: return c;
        }
    }

    void set_flags(bool zero, bool negative, bool half, bool carry) { z = zero, n = negative, h = half, c = carry; }

    void alu(int y, uint8_t v) {
        const int a = r[A], cy = c && (y == 1 || y == 3);
        int res;
        if (y < 2) {
            res = a + v + cy;
            set_flags(u8(res) == 0, false, (a & 15) + (v & 15) + cy > 15, res > 255);
        } else if (y < 4 || y == 7) {
            res = a - v - cy;
            set_flags(u8(res) == 0, true, (a & 15) < (v & 15) + cy, res < 0);
        } else {
            res = y == 4 ? a & v : y == 5 ? a ^ v : a | v;
            set_flags(res == 0, false, y == 4, false);
        }
        if (y != 7) r[A] = u8(res);
    }

    uint8_t shift(int y, uint8_t v) {
        const int cy = c;
        uint8_t res = 0;
        bool carry = y == 0 || y == 2 || y == 4 ? v >> 7 : v & 1;
        switch (y) {
            case 0: res = std::rotl(v, 1); break;
            case 1: res = std::rotr(v, 1); break;
            case 2: res = u8(v << 1 | cy); break;
            case 3: res = u8(v >> 1 | cy << 7); break;
            case 4: res = u8(v << 1); break;
            case 5: res = u8(v >> 1 | (v & 0x80)); break;
            case 6: res = std::rotl(v, 4), carry = false; break;
            default: res = v >> 1; break;
        }
        set_flags(res == 0, false, false, carry);
        return res;
    }

    void exec(const Instr& i) {
        const uint8_t op = i.op;
        const uint16_t imm = i.imm;
        const int y = op >> 3 & 7, zz = op & 7, p = op >> 4 & 3;
        if (i.cb) {
            const uint8_t v = get(zz);
            switch (op >> 6) {
                case 0: put(zz, shift(y, v)); break;
                case 1: set_flags((v >> y & 1) == 0, false, true, c); break;
                case 2: put(zz, u8(v & ~(1 << y))); break;
                default: put(zz, u8(v | 1 << y)); break;
            }
            return;
        }
        switch (op) {
            case 0x00: case 0x10: return;
            case 0x76: halted = true; return;
            case 0x01: case 0x11: case 0x21: case 0x31: set_pair(p, imm); return;
            case 0x02: case 0x12: write(pair(p), r[A]); return;
            case 0x0A: case 0x1A: r[A] = read(pair(p)); return;
            case 0x22: case 0x32: case 0x2A: case 0x3A: {
                const uint16_t at = hl();
                if (op & 8) {
                    r[A] = read(at);
                } else {
                    write(at, r[A]);
                }
                set_pair(2, u16(op < 0x30 ? at + 1 : at - 1));
                return;
            }
            case 0x03: case 0x13: case 0x23: case 0x33: set_pair(p, u16(pair(p) + 1)); return;
            case 0x0B: case 0x1B: case 0x2B: case 0x3B: set_pair(p, u16(pair(p) - 1)); return;
            case 0x08:
                write(imm, u8(sp));
                write(u16(imm + 1), u8(sp >> 8));
                return;
            case 0x09: case 0x19: case 0x29: case 0x39: {
                const int a = hl(), b = pair(p);
                set_flags(z, false, (a & 0xFFF) + (b & 0xFFF) > 0xFFF, a + b > 0xFFFF);
                set_pair(2, u16(a + b));
                return;
            }
            case 0x07: case 0x0F: case 0x17: case 0x1F:
                r[A] = shift(y, r[A]);
                z = false;
                return;
            case 0x27: {
                int a = r[A];
                if (n) {
                    a -= (h ? 6 : 0) + (c ? 0x60 : 0);
                } else {
                    const bool over = c || a > 0x99;
                    a += (h || (a & 15) > 9 ? 6 : 0) + (over ? 0x60 : 0);
                    c = over;
                }
                r[A] = u8(a);
                z = r[A] == 0;
                h = false;
                return;
            }
            case 0x2F:
                r[A] = u8(~r[A]);
                n = h = true;
                return;
            case 0x37: set_flags(z, false, false, true); return;
            case 0x3F: set_flags(z, false, false, !c); return;
            case 0xC1: case 0xD1: case 0xE1: set_pair(p, pop()); return;
            case 0xF1: {
                const uint16_t v = pop();
                r[A] = u8(v >> 8);
                set_flags(v & 128, v & 64, v & 32, v & 16);
                return;
            }
            case 0xC5: case 0xD5: case 0xE5: push(pair(p)); return;
            case 0xF5: push(u16(r[A] << 8 | z << 7 | n << 6 | h << 5 | c << 4)); return;
            case 0xE0: write(u16(0xFF00 | imm), r[A]); return;
            case 0xF0: r[A] = read(u16(0xFF00 | imm)); return;
            case 0xE2: write(u16(0xFF00 | r[1]), r[A]); return;
            case 0xF2: r[A] = read(u16(0xFF00 | r[1])); return;
            case 0xEA: write(imm, r[A]); return;
            case 0xFA: r[A] = read(imm); return;
            case 0xE8: case 0xF8: {
                const int s = sp;
                set_flags(false, false, (s & 15) + (imm & 15) > 15, (s & 255) + (imm & 255) > 255);
                set_pair(op == 0xE8 ? 3 : 2, u16(s + i.offset()));
                return;
            }
            case 0xF9: sp = hl(); return;
            case 0xF3: ime = false; return;
            case 0xFB: ime = true; return;
            default: break;
        }
        if (op < 0x40 && zz < 6) {
            const uint8_t v = get(y);
            const uint8_t res = u8(zz == 4 ? v + 1 : v - 1);
            set_flags(res == 0, zz == 5, zz == 4 ? (v & 15) == 15 : (v & 15) == 0, c);
            put(y, res);
        } else if (op < 0x40) {
            put(y, u8(imm));
        } else if (op < 0x80) {
            put(y, get(zz));
        } else if (op < 0xC0) {
            alu(y, get(zz));
        } else {
            alu(y, u8(imm));
        }
    }

    /// Enter the handler of an interrupt that is due, if any.
    void interrupt() {
        const unsigned pending = ram[0xFF0F] & ram[0xFFFF] & 0x1Fu;
        if (pending == 0) return;
        halted = false;
        if (!ime) return;
        const int k = std::countr_zero(pending);
        ime = false;
        ram[0xFF0F] &= u8(~(1 << k));
        push(pc);
        pc = u16(0x40 + 8 * k);
        tick(5);
    }

    Instr fetch() const {
        return *decode(loc(bank(), pc), [&](uint16_t k) { return std::optional(read(u16(pc + k))); });
    }

    /// Execute one instruction. Returns whether it was a legal one.
    bool step(const Instr& i) {
        const uint16_t next = i.next_addr();
        pc = next;
        const Flow flow = i.flow();
        const bool taken = !flow.conditional() || test(flow.cond);
        switch (flow.kind) {
            case Flow::Next: exec(i); break;
            case Flow::Jump: case Flow::JumpIf:
                if (taken) pc = flow.to;
                break;
            case Flow::Call: case Flow::CallIf:
                if (taken) {
                    push(next);
                    pc = flow.to;
                }
                break;
            case Flow::Ret: case Flow::RetIf:
                if (taken) pc = pop();
                break;
            case Flow::Reti:
                pc = pop();
                ime = true;
                break;
            case Flow::JumpHl: pc = hl(); break;
            case Flow::Illegal: return false;
        }
        tick(2);
        return true;
    }
};

Rom load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Error{std::string("cannot read ") + path};
    return Rom({std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
}

struct Hit {
    uint64_t times = 0;
    /// The location executed before it the first time.
    Loc from = 0;
    /// Values seen in A, B, C, D, E, H, L before the instruction.
    std::array<std::bitset<256>, 7> values;
    /// Addresses it used, if it uses a register pair as one.
    std::set<uint16_t> addresses;
    /// Where it went, if that is computed.
    std::set<Loc> targets;
};

/// Whether an instruction jumps to an address that is not part of it.
bool jumps_anywhere(const Instr& i) {
    if (i.cb) return false;
    const bool ret = i.op == 0xC9 || i.op == 0xD9 || (i.op & 0xE7) == 0xC0;
    return ret || i.op == 0xE9 || (i.op == 0xC3 && addr_of(i.loc) >= 0x8000);
}

/// The register pair an instruction uses as an address: 0 BC, 1 DE, 2 HL.
std::optional<int> pointer(const Instr& i) {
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

/// What the analysis says about a register at some instruction.
struct Claim {
    std::bitset<256> values;
    /// There is a path on which the value is not known.
    bool open = false;
};
/// And about the address it uses.
struct Lead {
    Ranges reach;
    bool open = false;
    std::string why;
};
struct Claims {
    std::map<Loc, std::array<Claim, 7>> registers;
    std::map<Loc, Lead> pointers;
};

/// Go through every scope once more and note the registers at each instruction.
Claims claims(Analyzer& a) {
    Claims out;
    for (const ScopeId s : a.live_scopes()) {
        const Scope& sc = a.sc[s];
        State st = *sc.entry;
        for (size_t n = 0; n < sc.instrs.size(); n++) {
            const Instr& i = sc.instrs[n];
            for (Key r = 0; r < 7; r++) {
                Claim& c = out.registers[i.loc][r];
                if (const auto v = a.ar.number(st.r[r])) {
                    c.values.set(*v & 0xFF);
                } else {
                    c.open = true;
                }
            }
            if (const auto pair = pointer(i)) {
                Lead& lead = out.pointers[i.loc];
                State copy = st;
                const E addr = copy.value(a.ar, *pair);
                const Pointer* p = a.pointers.get({s, addr});
                if (const auto v = a.ar.as_const(addr)) {
                    lead.reach.merge(Ranges(*v));
                } else if (p && !p->reach.empty() && p->reach.size() < 0x10000) {
                    lead.reach.merge(p->reach);
                } else {
                    lead.open = true;
                    lead.why = std::format("{} {}", p ? p->reach.empty() ? "no value" : "any" : "not asked", a.show(addr));
                }
            }
            const auto here = [n](const auto& x) { return x.first == n; };
            if (i.flow().kind != Flow::Next) {
                const auto after = std::find_if(sc.after_call.begin(), sc.after_call.end(), here);
                if (after != sc.after_call.end()) st = after->second;
                continue;
            }
            Log log;
            Env env = a.env(sc.func, s, i.loc, log);
            const auto operand = std::find_if(sc.computed.begin(), sc.computed.end(), here);
            if (operand != sc.computed.end()) env.operand = operand->second;
            st.exec(env, i);
            if (is_banked(i.loc) && !st.bank(a.ar)) st.set_bank(a.ar, bank_of(i.loc));
        }
    }
    return out;
}

/// Compare what the analysis is certain of with what happened.
void compare_values(const std::map<Loc, Hit>& hits, Analyzer& a) {
    const Claims all = claims(a);
    size_t certain = 0, wrong = 0, total = 0;
    std::vector<std::string> examples;
    for (const auto& [l, hit] : hits) {
        const auto claim = all.registers.find(l);
        if (addr_of(l) >= 0x8000 || claim == all.registers.end()) continue;
        for (size_t r = 0; r < 7; r++) {
            total++;
            const Claim& c = claim->second[r];
            if (c.open) continue;
            certain++;
            const auto surprise = hit.values[r] & ~c.values;
            if (surprise.none()) continue;
            wrong++;
            const auto first = [](const std::bitset<256>& b) {
                size_t v = 0;
                while (v < 255 && !b[v]) v++;
                return v;
            };
            if (examples.size() < 12) {
                examples.push_back(std::format("  wrong at {}: {} is {:02X}{}, but was {:02X}", show_loc(l), "ABCDEHL"[r],
                                               first(c.values), c.values.count() > 1 ? " or others" : "", first(surprise)));
            }
        }
    }
    std::puts(std::format("  registers: {} of {} known, {} of those wrong ({:.2f}%)", certain, total, wrong,
                          100.0 * static_cast<double>(wrong) / static_cast<double>(std::max<size_t>(certain, 1))).c_str());
    size_t used = 0, open = 0, estimated = 0, missed = 0, one = 0;
    std::vector<size_t> sizes;
    for (const auto& [l, hit] : hits) {
        const auto lead = all.pointers.find(l);
        if (hit.addresses.empty() || lead == all.pointers.end()) continue;
        used++;
        const Ranges& r = lead->second.reach;
        const auto gone = std::find_if(hit.addresses.begin(), hit.addresses.end(), [&](uint16_t x) { return !r.contains(x); });
        if (lead->second.open) {
            open++;
            if (std::getenv("OPEN")) std::puts(std::format("  unknown pointer at {}: {}", show_loc(l), lead->second.why).c_str());
        } else if (gone != hit.addresses.end()) {
            missed++;
            if (examples.size() < 24) {
                examples.push_back(std::format("  wrong pointer at {}: was {:04X}; {} addresses from {:04X} to {:04X}{}", show_loc(l),
                                               *gone, r.size(), r.empty() ? 0 : r.min(), r.empty() ? 0 : r.max(), r.certain() ? "" : " estimated"));
            }
        } else {
            estimated += !r.certain();
            one += r.size() == 1;
            sizes.push_back(r.size());
        }
    }
    std::sort(sizes.begin(), sizes.end());
    std::puts(std::format("  pointers: {} used, {} right ({} of them one address, {} an estimate; median {} addresses), {} wrong, {} unknown",
                          used, sizes.size(), one, estimated, sizes.empty() ? 0 : sizes[sizes.size() / 2], missed, open).c_str());
    if (std::getenv("WRONG")) {
        for (const std::string& e : examples) std::puts(e.c_str());
    }
}

/// A place in RAM, whichever version of the code is there.
Loc plain(Loc l) { return addr_of(l) >= 0x8000 ? in_version(0, addr_of(l)) : l; }

/// Compare the lists of targets with where jumps went. With `WITNESSES=file`, write that to
/// a file for `gblanes --witnesses`.
void compare_jumps(const std::map<Loc, Hit>& hits, Analyzer& a) {
    struct List {
        std::set<Loc> targets;
        bool complete = true;
    };
    std::map<Loc, List> lists;
    std::set<ScopeId> listed;
    for (const JumpId id : a.live_jumps()) {
        const Jump& j = a.jumps[id];
        if (j.kind == JumpKind::Code) continue;
        listed.insert(j.scope);
        // In RAM there can be several versions of the code.
        List& x = lists[plain(j.loc)];
        for (const auto& [to, _] : j.targets) x.targets.insert(to);
        // A target in a bank that does not matter can be listed in another one.
        x.complete = x.complete && j.has_all();
    }
    // In another copy of the same code the target can be plain, so that there is no list.
    for (const ScopeId s : a.live_scopes()) {
        const Scope& scope = a.sc[s];
        if (listed.contains(s) || scope.instrs.empty()) continue;
        const auto x = lists.find(plain(scope.instrs.back().loc));
        if (x == lists.end()) continue;
        for (const Edge& e : scope.succ) {
            const Loc to = a.sc[e.to].loc;
            if (to == EXIT) x->second.complete = false;
            else x->second.targets.insert(plain(to));
        }
    }
    std::ofstream file;
    if (const char* name = std::getenv("WITNESSES")) file.open(name);
    size_t used = 0, complete = 0, wrong = 0, unlisted = 0;
    std::vector<std::string> examples;
    for (const auto& [l, list] : lists) {
        const auto hit = hits.find(l);
        if (hit == hits.end() || hit->second.targets.empty()) continue;
        used++;
        complete += list.complete;
        std::vector<Loc> missing;
        for (const Loc to : hit->second.targets) {
            if (file.is_open())
                file << std::format("{:02X}:{:04X} {:02X}:{:04X}\n", bank_of(l), addr_of(l), bank_of(to), addr_of(to));
            if (!list.targets.contains(to)) missing.push_back(to);
        }
        if (missing.empty()) continue;
        (list.complete ? wrong : unlisted)++;
        if (examples.size() < 12) {
            examples.push_back(std::format("  {} at {}: went to {}", list.complete ? "wrong list" : "incomplete list",
                                           show_loc(l), show_loc(missing[0])));
        }
    }
    std::puts(std::format("  computed jumps: {} used, {} with a list that is called complete, {} of those wrong; {} "
                          "others miss a target",
                          used, complete, wrong, unlisted)
                  .c_str());
    if (std::getenv("WRONG")) {
        for (const std::string& e : examples) std::puts(e.c_str());
    }
}

/// Check what the listing leaves out because it has no effect after a routine returns. The program is
/// played twice with the same buttons. In one of them, garbage is written over all of that each time
/// that a routine returns. Nothing may come of it: the same instructions have to run, and every store
/// has to be the same that can be seen from outside.
class Scrambler {
public:
    /// With `used`, a single result that does have an effect is overwritten instead. Then the two
    /// should become different, or this check would not notice anything.
    struct Used {
        FuncId f;
        Key what;
    };

    Scrambler(const Analyzer& analyzer, const Liveness& live) : a(analyzer) {
        for (FuncId f = 0; f < a.f.size(); f++) {
            const Func& x = a.f[f];
            if (x.retired || x.kind.tag == Kind::Main || version_of(x.entry) != 0) continue;
            Routine r;
            for (Key k = 0; k <= reg::FC; k++) {
                if (!live.matters(f, k)) r.registers.push_back(k);
                const Node n = x.summary ? a.ar.node(x.summary->r[k]) : Node{};
                const bool result = x.summary && (n.op != Op::In || n.a != f || n.b != k);
                if (!result) continue;
                (live.matters(f, k) ? r.used : r.results).insert(k);
            }
            const auto cell = [&](uint8_t bank, unsigned at) {
                const Key k = mem_key(bank, static_cast<uint16_t>(at));
                const bool result = x.summary && (x.summary->mem.contains(k) || x.summary->mem.contains(a.leads.banks.any(k)));
                if (live.matters(f, k)) return;
                (result ? r.known_cells : r.other_cells).push_back({k, bank, static_cast<uint16_t>(at)});
            };
            const uint8_t banks = a.opt.cgb ? 7 : 1;
            for (unsigned at = 0xC000; at < 0xD000; at++) cell(0, at);
            for (uint8_t bank = 1; bank <= banks; bank++) {
                for (unsigned at = 0xD000; at < 0xE000; at++) cell(a.opt.cgb ? bank : uint8_t{0}, at);
            }
            for (unsigned at = 0xFF80; at < 0xFFFF; at++) cell(0, at);
            routines.emplace(x.entry, std::pair(f, std::move(r)));
        }
        // A jump to the start of the routine that it is in is a loop and enters nothing.
        for (const Site& x : a.sites) {
            for (const FuncId g : x.callees) ways_in.emplace(plain(x.loc), a.f[g].entry);
        }
        for (const ScopeId s : a.live_scopes()) {
            const Scope& x = a.sc[s];
            const FuncId own = x.ctx != 0 ? a.frames[x.ctx].func : x.func;
            const auto note = [&](Loc from, Loc to) {
                const auto known = routines.find(to);
                if (known != routines.end() && known->second.first != own) ways_in.emplace(plain(from), to);
            };
            for (size_t n = 1; n < x.instrs.size(); n++) note(x.instrs[n - 1].loc, x.instrs[n].loc);
            for (const Edge& e : x.succ) {
                if (!x.instrs.empty()) note(x.instrs.back().loc, a.sc[e.to].loc);
            }
        }
    }

    /// Play for that many instructions. Returns whether everything was the same.
    bool play(const Rom& rom, bool cgb, uint64_t steps, uint32_t seed, std::optional<Used> only = std::nullopt) {
        Cpu plain(rom, cgb), mixed(rom, cgb);
        plain.rng = mixed.rng = seed;
        std::vector<std::pair<uint16_t, uint8_t>> here, there;
        plain.seen = &here;
        mixed.seen = &there;
        entered.clear();
        last.clear();
        for (uint64_t n = 0; n < steps; n++) {
            here.clear();
            there.clear();
            const uint16_t before = plain.sp;
            plain.interrupt();
            mixed.interrupt();
            if (plain.sp != before) enter(plain, std::nullopt);
            const auto same = [&] {
                return plain.pc == mixed.pc && plain.sp == mixed.sp && plain.ime == mixed.ime && plain.halted == mixed.halted &&
                       plain.bank() == mixed.bank() && here == there;
            };
            Loc at = loc(plain.bank(), plain.pc);
            if (same() && plain.halted) {
                plain.tick(1);
                mixed.tick(1);
                continue;
            }
            if (same()) {
                const Instr i = plain.fetch(), j = mixed.fetch();
                const uint16_t sp = plain.sp;
                if (!plain.step(i)) {
                    ended.push_back(std::format("  scrambled: a play ended at an illegal opcode after {} steps, at {}", n, show_loc(at)));
                    return true;
                }
                played++;
                mixed.step(j);
                const Flow flow = i.flow();
                const bool returned = (flow.kind == Flow::Ret || flow.kind == Flow::RetIf || flow.kind == Flow::Reti) && plain.sp != sp;
                if (same()) {
                    if (returned) leave(mixed, sp, only);
                    if (!i.cb && (i.op == 0x31 || i.op == 0xF9)) entered.clear();
                    enter(plain, at);
                    continue;
                }
            }
            wrong = std::format("after {} instructions, at {}", n, show_loc(at));
            return false;
        }
        return true;
    }

    /// Instructions, returns of routines that are known, and how often one of the results was overwritten.
    size_t played = 0, returns = 0, scrambled = 0;
    std::set<std::pair<FuncId, Key>> results;
    std::string wrong;
    /// Plays that were over too soon. What would have come after that was not compared.
    std::vector<std::string> ended;
    /// The routines that have returned last, and where their return address was.
    std::deque<std::pair<FuncId, uint16_t>> last;
    /// Results with an effect of routines that have returned.
    std::set<std::pair<FuncId, Key>> could_use;

private:
    struct Routine {
        struct Cell {
            Key key;
            uint8_t bank;
            uint16_t at;
        };
        /// What has no effect. The first cells are those that the listing would name.
        std::vector<Key> registers;
        std::vector<Cell> known_cells, other_cells;
        /// The registers that it would name, and those that it does name.
        std::set<Key> results, used;
    };
    const Analyzer& a;
    std::map<Loc, std::pair<FuncId, Routine>> routines;
    /// Instructions that lead to the start of a routine.
    std::set<std::pair<Loc, Loc>> ways_in;
    /// Routines that are running, with the stack pointer they started with.
    std::vector<std::pair<const std::pair<FuncId, Routine>*, uint16_t>> entered;
    uint32_t rng = 0x9E37'79B9;

    uint8_t garbage() {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return u8(1 + rng % 255);
    }

    /// Control has come from the instruction at `from`, or an interrupt has arrived.
    void enter(const Cpu& cpu, std::optional<Loc> from) {
        const auto x = routines.find(loc(cpu.bank(), cpu.pc));
        if (x == routines.end() || (from && !ways_in.contains({*from, x->first}))) return;
        const std::pair now(&x->second, cpu.sp);
        if (std::find(entered.begin(), entered.end(), now) == entered.end()) entered.push_back(now);
        if (entered.size() > 1000) entered.erase(entered.begin());
    }

    void overwrite(Cpu& cpu, Key k) {
        const uint8_t by = garbage();
        switch (k) {
            case reg::A: cpu.r[Cpu::A] ^= by; break;
            case reg::FZ: cpu.z = !cpu.z; break;
            case reg::FN: cpu.n = !cpu.n; break;
            case reg::FH: cpu.h = !cpu.h; break;
            case reg::FC: cpu.c = !cpu.c; break;
            default: cpu.r[k - reg::B] ^= by; break;
        }
    }

    void note(FuncId f, Key k) {
        results.emplace(f, k);
        scrambled++;
    }

    /// A `ret` has taken its address from `sp`.
    void leave(Cpu& cpu, uint16_t sp, const std::optional<Used>& only) {
        std::erase_if(entered, [&](const auto& x) {
            if (x.second > sp) return false;
            if (x.second < sp) return true;
            const auto& [f, r] = *x.first;
            returns++;
            for (const Key k : r.used) could_use.emplace(f, k);
            if (only) {
                if (only->f == f) overwrite(cpu, only->what);
                return true;
            }
            for (const Key k : r.registers) {
                overwrite(cpu, k);
                if (r.results.contains(k)) note(f, k);
            }
            for (const auto* cells : {&r.known_cells, &r.other_cells}) {
                // Not all of them each time, or it would take forever.
                constexpr size_t MANY = 64;
                const size_t first = cells->empty() ? 0 : (garbage() << 8 | garbage()) % cells->size();
                for (size_t n = 0; n < std::min(MANY, cells->size()); n++) {
                    const auto [k, bank, at] = (*cells)[(first + n) % cells->size()];
                    if (at >= 0xFF80) cpu.ram[at] ^= garbage();
                    else cpu.wram[at < 0xD000 ? at - 0xC000u : std::max<unsigned>(bank, 1) * 0x1000u + at - 0xD000u] ^= garbage();
                    if (cells == &r.known_cells) note(f, k);
                }
            }
            last.emplace_back(f, sp);
            if (last.size() > 6) last.pop_front();
            return true;
        });
    }
};

/// Play several times, each with other buttons.
void scramble(const Rom& rom, bool cgb, Analyzer& a, uint64_t steps, uint32_t times) {
    const Liveness live(a);
    Scrambler check(a, live);
    constexpr uint32_t SEEDS[] = {0x1234'5678, 0x0BAD'CAFE, 0x7E57'AB1E, 0x5EED'0001, 0xC0FF'EE11};
    size_t same = 0;
    for (uint32_t n = 0; n < times; n++) {
        if (check.play(rom, cgb, steps, SEEDS[n % 5] + n / 5)) {
            same++;
            continue;
        }
        std::puts(std::format("  scrambled: DIFFERENT {}", check.wrong).c_str());
        for (const auto& [f, sp] : check.last) std::puts(std::format("    after {}, called at ${:04X}", a.routine_name(f), sp).c_str());
    }
    std::puts(std::format("  scrambled: {} of {} plays the same; {} instructions, {} returns, {} results without effect were overwritten {} times",
                          same, times, check.played, check.returns, check.results.size(), check.scrambled).c_str());
    for (const std::string& line : check.ended) std::puts(line.c_str());
    // The other way around, for some results that do have an effect, each by itself.
    std::vector<std::pair<FuncId, Key>> used(check.could_use.begin(), check.could_use.end());
    uint32_t rng = SEEDS[0];
    for (size_t n = used.size(); n > 1; n--) {
        rng = rng * 1'664'525 + 1'013'904'223;
        std::swap(used[n - 1], used[(rng >> 8) % n]);
    }
    constexpr size_t SOME = 200;
    if (used.size() > SOME) used.resize(SOME);
    size_t noticed = 0, plays = 0;
    for (const auto& [f, k] : used) {
        size_t found = 0;
        for (uint32_t n = 0; n < times; n++) found += check.play(rom, cgb, steps, SEEDS[n % 5] + n / 5, Scrambler::Used{f, k}) ? 0 : 1;
        noticed += found > 0 ? 1 : 0;
        plays += found;
        if (found == 0 && std::getenv("WRONG")) std::puts(std::format("  not noticed: {} of {}", a.key_name(k), a.routine_name(f)).c_str());
    }
    std::puts(std::format("  scrambled: {} of {} other results changed something when they were overwritten, in {} of {} plays",
                          noticed, used.size(), plays, used.size() * times).c_str());
}

/// Write what `gblanes` writes, under the same names.
void write_listing(const std::filesystem::path& folder, const std::filesystem::path& rom, Analyzer& a) {
    const Report report(a);
    const auto write = [&](const char* extension, const auto& body) {
        std::filesystem::path p = folder / rom.stem();
        p += extension;
        std::ofstream to(p, std::ios::binary);
        body(to);
        to.close();
        if (!to) throw Error{"cannot write " + p.string()};
    };
    write(".asm", [&](std::ostream& to) { report.disassembly(to); });
    write(".json", [&](std::ostream& to) { report.json(to); });
}

void run(const std::vector<const char*>& args) {
    if (args.empty()) throw Error{"Usage: recall <rom> [million instructions] [time limit in seconds]"};
    const Rom rom = load(args[0]);
    const uint64_t steps = (args.size() > 1 ? std::strtoull(args[1], nullptr, 10) : 40) * 1'000'000;
    const bool cgb = (rom.cgb_flag & 0x80) != 0;
    Cpu cpu(rom, cgb);
    std::map<Loc, Hit> hits;
    Loc prev = 0;
    std::optional<Loc> trace;
    std::deque<std::string> trail;
    if (const char* t = std::getenv("TRACE")) {
        char* rest = nullptr;
        const auto b = std::strtoul(t, &rest, 16);
        if (*rest != ':') throw Error{"use TRACE=bb:aaaa"};
        trace = loc(static_cast<uint16_t>(b), static_cast<uint16_t>(std::strtoul(rest + 1, nullptr, 16)));
    }
    std::optional<std::pair<uint64_t, Loc>> died;
    for (uint64_t n = 0; n < steps; n++) {
        cpu.interrupt();
        if (cpu.halted) {
            cpu.tick(1);
            continue;
        }
        const Instr i = cpu.fetch();
        Hit& hit = hits.try_emplace(i.loc, Hit{0, prev, {}, {}, {}}).first->second;
        hit.times++;
        for (size_t k = 0; k < 7; k++) hit.values[k].set(cpu.r[k == 0 ? Cpu::A : k - 1]);
        if (const auto pair = pointer(i)) hit.addresses.insert(cpu.pair(*pair));
        prev = i.loc;
        if (trace) {
            trail.push_back(std::format("{} sp={:04X} top={:04X} af={:02X} bc={:04X} de={:04X} hl={:04X}",
                                        show_loc(i.loc), cpu.sp, cpu.top(), cpu.r[Cpu::A], cpu.pair(0), cpu.pair(1),
                                        cpu.hl()));
            if (trail.size() > 60) trail.pop_front();
            if (i.loc == *trace) {
                for (const std::string& line : trail) std::puts(line.c_str());
                return;
            }
        }
        if (!cpu.step(i)) {
            died = {n, i.loc};
            break;
        }
        if (jumps_anywhere(i) && cpu.pc != u16(addr_of(i.loc) + i.len)) {
            hit.targets.insert(loc(cpu.pc >= 0x4000 && cpu.pc < 0x8000 ? cpu.bank() : uint16_t{0}, cpu.pc));
        }
    }

    Options options;
    options.cgb = cgb;
    if (args.size() > 2) options.time_limit = std::chrono::seconds(std::strtoul(args[2], nullptr, 10));
    Analyzer a(rom, options);
    a.run_passes();
    if (const char* folder = std::getenv("LISTING")) write_listing(folder, args[0], a);
    if (const char* times = std::getenv("SCRAMBLE")) return scramble(rom, cgb, a, steps, static_cast<uint32_t>(std::strtoul(times, nullptr, 10)));
    // Instructions found, and whether only on paths thought impossible.
    std::map<Loc, bool> known;
    for (const ScopeId s : a.live_scopes()) {
        for (const Instr& i : a.sc[s].instrs) {
            bool& never = known.try_emplace(i.loc, true).first->second;
            never = never && a.never_run.contains(s);
        }
    }
    // Instructions that start inside another one: at most one of them is real.
    size_t overlap = 0;
    Loc end = 0;
    for (const auto& [l, _] : known) {
        if (addr_of(l) >= 0x8000) continue;
        if (l < end) overlap++;
        const auto i = decode(l, [&, l = l](uint16_t k) {
            return std::optional(a.rom->byte(beside(l, static_cast<uint16_t>(addr_of(l) + k) & 0x7FFF)));
        });
        end = l + i->len;
    }
    std::set<Loc> certain;
    for (const ScopeId s : a.certain) {
        for (const Instr& i : a.sc[s].instrs) certain.insert(i.loc);
    }
    size_t executed = 0, dead = 0;
    std::vector<std::pair<Loc, Hit>> missed;
    for (const auto& [l, hit] : hits) {
        if (addr_of(l) >= 0x8000) continue;
        executed++;
        const auto found = known.find(l);
        if (found == known.end()) {
            missed.emplace_back(l, hit);
        } else if (found->second) {
            dead++;
        }
    }
    const size_t found = executed - missed.size();
    std::string text = std::format(
        "{}: executed {} distinct ROM instructions, {} found ({:.2f}%), {} missed, {} thought impossible; analysis "
        "found {} ({} without guessing), {} overlap{}",
        rom.title, executed, found, 100.0 * static_cast<double>(found) / static_cast<double>(std::max<size_t>(executed, 1)),
        missed.size(), dead, known.size(), certain.size(), overlap, a.stopped ? "; INCOMPLETE" : "");
    if (died) text += std::format("; EMULATION CRASHED after {} at {}", died->first, show_loc(died->second));
    std::puts(text.c_str());
    // Where execution first left the known code.
    int shown = 0;
    for (const auto& [l, hit] : missed) {
        if (!known.contains(hit.from) && addr_of(hit.from) < 0x8000) continue;
        std::puts(std::format("  missed {} reached from {} ({} times)", show_loc(l), show_loc(hit.from), hit.times).c_str());
        if (++shown == 15) break;
    }
    compare_values(hits, a);
    compare_jumps(hits, a);
    if (a.given_up > 0) std::puts(std::format("  values: {} stores through pointers were given up on", a.given_up).c_str());
    if (a.less_exact_passes > 0) {
        std::puts(std::format("  values: {} cells and stacks were followed less exactly at the end; this happened in {} passes", a.less_exact, a.less_exact_passes).c_str());
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        run({argv + 1, argv + argc});
        return 0;
    } catch (const Error& e) {
        std::fprintf(stderr, "%s\n", e.text.c_str());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
    }
    return 1;
}
