#include "rom.hpp"

#include <algorithm>
#include <bit>
#include <format>
#include <iterator>

namespace gblanes {

void append_hex(std::string& out, uint32_t v, int width) {
    char buf[8];
    int n = 0;
    do {
        buf[n++] = "0123456789ABCDEF"[v & 15];
        v >>= 4;
    } while (v);
    for (int i = n; i < width; i++) out += '0';
    while (n) out += buf[--n];
}

std::string show_loc(Loc l) {
    std::string s;
    if (addr_of(l) >= 0x8000) {
        s = "RAM";
    } else {
        append_hex(s, bank_of(l), 2);
    }
    s += ':';
    append_hex(s, addr_of(l), 4);
    return s;
}

const char* name_of(Mbc m) {
    switch (m) {
        case Mbc::None: return "None";
        case Mbc::Mbc1: return "Mbc1";
        case Mbc::Mbc2: return "Mbc2";
        case Mbc::Mbc3: return "Mbc3";
        case Mbc::Mbc5: return "Mbc5";
    }
    return "";
}

namespace {

Mbc controller(uint8_t type) {
    switch (type) {
        case 0x00: case 0x08: case 0x09: return Mbc::None;
        case 0x01: case 0x02: case 0x03: return Mbc::Mbc1;
        case 0x05: case 0x06: return Mbc::Mbc2;
        case 0x0F: case 0x10: case 0x11: case 0x12: case 0x13: return Mbc::Mbc3;
        case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: return Mbc::Mbc5;
        default: throw Error{std::format("unsupported cartridge type ${:02X}", type)};
    }
}

}  // namespace

Rom::Rom(std::vector<uint8_t> image) : data(std::move(image)) {
    if (data.size() < 0x150) throw Error{std::format("only {} bytes long, too short for a header", data.size())};
    const size_t n = std::bit_ceil(std::max<size_t>((data.size() + 0x3FFF) / 0x4000, 2));
    if (n > 512) throw Error{std::format("{} bytes is larger than any Game Boy cartridge", data.size())};
    data.resize(n * 0x4000, 0xFF);
    banks = static_cast<uint16_t>(n);
    cart_type = data[0x147];
    cgb_flag = data[0x143];
    mbc = controller(cart_type);
    constexpr uint8_t RAM_SIZES[] = {0, 1, 1, 4, 16, 8};
    if (data[0x149] < std::size(RAM_SIZES)) ram_banks = RAM_SIZES[data[0x149]];
    if (mbc == Mbc::Mbc2) ram_banks = 1;
    constexpr uint8_t WITH_RAM[] = {0x02, 0x03, 0x08, 0x09, 0x0C, 0x0D, 0x10, 0x12, 0x13, 0x1A, 0x1B, 0x1D, 0x1E, 0x22, 0xFC, 0xFD, 0xFE, 0xFF};
    has_ram = ram_banks != 0 || std::ranges::find(WITH_RAM, cart_type) != std::end(WITH_RAM);
    if (mbc == Mbc::None && n > 2) {
        throw Error{std::format("header says no bank controller, but the ROM has {} banks", n)};
    }
    for (size_t i = 0x134; i < 0x143 && data[i]; i++) {
        title += data[i] >= 0x20 && data[i] < 0x7F ? static_cast<char>(data[i]) : '?';
    }
}

uint16_t Rom::effective_bank(uint8_t lo, uint8_t hi) const {
    auto nonzero = [](int v) { return v == 0 ? 1 : v; };
    int bank = 1;
    switch (mbc) {
        case Mbc::None: break;
        case Mbc::Mbc1: bank = nonzero(lo & 0x1F) | (hi & 3) << 5; break;
        case Mbc::Mbc2: bank = nonzero(lo & 0x0F); break;
        case Mbc::Mbc3: bank = nonzero(lo & 0x7F); break;
        case Mbc::Mbc5: bank = lo | (hi & 1) << 8; break;
    }
    return static_cast<uint16_t>(bank % banks);
}

bool Rom::has_high_bank() const {
    switch (mbc) {
        case Mbc::Mbc1: return banks > 32;
        case Mbc::Mbc5: return banks > 256;
        default: return false;
    }
}

std::pair<uint8_t, uint8_t> Rom::bank_regs(uint16_t bank) const {
    // A 0 selects bank 1. But that is decided before the bits that the ROM is too small for are
    // cut off, so a number with only such bits selects bank 0.
    if (bank == 0 && mbc != Mbc::Mbc5) bank = banks;
    switch (mbc) {
        case Mbc::Mbc1: return {static_cast<uint8_t>(bank & 0x1F), static_cast<uint8_t>(bank >> 5)};
        case Mbc::Mbc5: return {static_cast<uint8_t>(bank), static_cast<uint8_t>(bank >> 8)};
        default: return {static_cast<uint8_t>(bank), uint8_t{0}};
    }
}

}  // namespace gblanes
