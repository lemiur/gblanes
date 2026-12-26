// SM83 instruction decoding and RGBDS-style text.

#pragma once

#include "rom.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace gblanes {

/// Condition codes in encoding order.
enum class Cond : uint8_t { Nz, Z, Nc, C };

/// What an instruction does to the flow of control.
struct Flow {
    enum Kind : uint8_t { Next, Jump, JumpIf, Call, CallIf, Ret, RetIf, Reti, JumpHl, Illegal };
    Kind kind = Next;
    /// For `JumpIf`, `CallIf` and `RetIf`.
    Cond cond = Cond::Nz;
    /// For jumps and calls.
    uint16_t to = 0;

    bool conditional() const { return kind == JumpIf || kind == CallIf || kind == RetIf; }
};

struct Instr {
    Loc loc = 0;
    uint8_t op = 0;
    /// The instruction is `$CB`-prefixed and `op` is the byte after the prefix.
    bool cb = false;
    uint8_t len = 1;
    uint16_t imm = 0;

    uint16_t addr() const { return addr_of(loc); }
    uint16_t next_addr() const { return static_cast<uint16_t>(addr() + len); }
    /// The operand as a signed byte, widened.
    uint16_t offset() const { return static_cast<uint16_t>(static_cast<int8_t>(imm)); }

    bool is_push() const { return !cb && (op & 0xCF) == 0xC5; }
    bool is_pop() const { return !cb && (op & 0xCF) == 0xC1; }

    Flow flow() const;

    /// RGBDS syntax. `label` names a jump or call target.
    std::string text(const std::function<std::string(uint16_t)>& label) const;

private:
    uint16_t relative() const { return static_cast<uint16_t>(next_addr() + offset()); }
};

/// Length in bytes of an unprefixed instruction, or 0 if the opcode is illegal.
uint8_t length(uint8_t op);

/// Decode at `at`; `fetch(n)` returns the byte `n` past it, if it is known.
template <class Fetch>
std::optional<Instr> decode(Loc at, Fetch&& fetch) {
    const std::optional<uint8_t> op = fetch(uint16_t{0});
    if (!op) return std::nullopt;
    Instr i;
    i.loc = at;
    i.op = *op;
    if (*op == 0xCB) {
        const std::optional<uint8_t> second = fetch(uint16_t{1});
        if (!second) return std::nullopt;
        i.op = *second;
        i.cb = true;
        i.len = 2;
        return i;
    }
    const uint8_t len = length(*op);
    if (len >= 2) {
        const std::optional<uint8_t> lo = fetch(uint16_t{1});
        if (!lo) return std::nullopt;
        i.imm = *lo;
    }
    if (len == 3) {
        const std::optional<uint8_t> hi = fetch(uint16_t{2});
        if (!hi) return std::nullopt;
        i.imm = static_cast<uint16_t>(i.imm | *hi << 8);
    }
    i.len = std::max<uint8_t>(len, 1);
    return i;
}

}  // namespace gblanes
