// Cartridge image: header, memory bank controller, banked reads.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gblanes {

/// A code or data location: bank in the high half, CPU address in the low half.
/// Addresses outside `$4000-$7FFF` always use bank 0.
using Loc = uint32_t;

constexpr bool in_switchable(uint32_t addr) { return addr >= 0x4000 && addr < 0x8000; }

constexpr Loc loc(uint16_t bank, uint16_t addr) {
    return static_cast<Loc>(in_switchable(addr) ? bank : 0) << 16 | addr;
}
constexpr uint16_t addr_of(Loc l) { return static_cast<uint16_t>(l); }
constexpr uint16_t bank_of(Loc l) { return static_cast<uint16_t>(l >> 16); }
constexpr bool is_banked(Loc l) { return in_switchable(addr_of(l)); }

/// Code in RAM can be a different one every time. Then the place of the bank has a number for
/// what is there: see `Analyzer::versions`. 0 means whatever is there.
constexpr Loc in_version(uint16_t version, uint16_t addr) { return static_cast<Loc>(version) << 16 | addr; }
constexpr uint16_t version_of(Loc l) { return addr_of(l) >= 0x8000 ? bank_of(l) : uint16_t{0}; }

/// The location of `addr` as seen from code at `from`, when `mapped` is in the
/// switchable area. Code there only ever sees its own bank.
constexpr Loc beside(Loc from, uint16_t addr, std::optional<uint16_t> mapped = std::nullopt) {
    if (addr >= 0x8000) return in_version(version_of(from), addr);
    return loc(is_banked(from) ? bank_of(from) : mapped.value_or(1), addr);
}

std::string show_loc(Loc l);

/// Append `v` in upper case hexadecimal, with at least `width` digits.
void append_hex(std::string& out, uint32_t v, int width);

/// Append `v` as `$1F` or `$1F2E`.
inline void append_value(std::string& out, uint32_t v, int width) {
    out += '$';
    append_hex(out, v, width);
}

enum class Mbc { None, Mbc1, Mbc2, Mbc3, Mbc5 };

const char* name_of(Mbc m);

/// Something is wrong with the input; the message is for the user.
struct Error {
    std::string text;
};

struct Rom {
    std::vector<uint8_t> data;
    Mbc mbc = Mbc::None;
    uint16_t banks = 2;
    std::string title;
    /// Header byte `$0143`: bit 7 set means the game knows about the Color.
    uint8_t cgb_flag = 0;
    uint8_t cart_type = 0;
    /// How many banks of RAM the cartridge has, going by its header.
    uint8_t ram_banks = 0;
    /// Whether the cartridge has RAM. A few headers name the chip, but not the size.
    bool has_ram = false;
    /// How many cells the RAM of an MBC2 has.
    static constexpr uint16_t HALF_CELLS = 0x200;
    /// How far most of work RAM is from its copy, which starts at `$E000`.
    static constexpr uint16_t ECHO = 0x2000;

    /// Throws `Error` if this is not a ROM the analyzer can handle.
    explicit Rom(std::vector<uint8_t> image);

    uint8_t byte(Loc l) const {
        const size_t addr = addr_of(l);
        const size_t i = addr < 0x4000 ? addr : bank_of(l) * size_t{0x4000} + (addr - 0x4000);
        return i < data.size() ? data[i] : 0xFF;
    }

    /// The bank mapped at `$4000` for the raw values last written to the
    /// controller's low and high bank registers.
    uint16_t effective_bank(uint8_t lo, uint8_t hi) const;
    /// The same for both registers in one word.
    uint16_t effective_bank(uint16_t regs) const {
        return effective_bank(static_cast<uint8_t>(regs), static_cast<uint8_t>(regs >> 8));
    }

    /// Whether the cartridge is large enough to use the high bank register.
    bool has_high_bank() const;

    /// Whether anything answers at an address in RAM. Without RAM in the cartridge there is nothing
    /// from `$A000` to `$BFFF`: what is read there can be anything, and nothing stays.
    bool has_cell(uint16_t a) const { return a < 0xA000 || a >= 0xC000 || has_ram; }
    /// Whether RAM at `a` only keeps the lower four bits of a byte: the RAM built into an MBC2.
    /// Nothing drives the other four lines when it is read, so they can be anything.
    bool keeps_half(uint16_t a) const { return mbc == Mbc::Mbc2 && a >= 0xA000 && a < 0xC000; }
    /// The first address of the cell at `a`. `$E000-$FDFF` is `$C000-$DDFF` once more, and the
    /// 512 cells of an MBC2 repeat all the way to `$BFFF`.
    uint16_t first_address(uint16_t a) const {
        if (in_copy(a)) return static_cast<uint16_t>(a - ECHO);
        return keeps_half(a) ? static_cast<uint16_t>(0xA000 | (a % HALF_CELLS)) : a;
    }

    /// Whether `a` is in the copy of work RAM.
    static bool in_copy(uint16_t a) { return a >= 0xC000 + ECHO && a < 0xFE00; }

    /// Whether the RAM bank register can also select a clock.
    bool has_clock() const { return cart_type == 0x0F || cart_type == 0x10; }

    /// Register values that map `bank`; the inverse of `effective_bank`.
    std::pair<uint8_t, uint8_t> bank_regs(uint16_t bank) const;

    /// Whether the controller can have `bank` at `$4000`. For bank 0 that depends on its kind
    /// and on how large the ROM is.
    bool can_map(uint16_t bank) const {
        const auto [lo, hi] = bank_regs(bank);
        return bank < banks && effective_bank(lo, hi) == bank;
    }
};

}  // namespace gblanes
