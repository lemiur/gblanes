#include "decode.hpp"

#include <format>

namespace gblanes {

uint8_t length(uint8_t op) {
    switch (op) {
        case 0xD3: case 0xDB: case 0xDD: case 0xE3: case 0xE4: case 0xEB: case 0xEC: case 0xED:
        case 0xF4: case 0xFC: case 0xFD:
            return 0;
        case 0x01: case 0x11: case 0x21: case 0x31: case 0x08:
        case 0xC2: case 0xC3: case 0xC4: case 0xCA: case 0xCC: case 0xCD:
        case 0xD2: case 0xD4: case 0xDA: case 0xDC: case 0xEA: case 0xFA:
            return 3;
        case 0x10: case 0x18: case 0x20: case 0x28: case 0x30: case 0x38: case 0xCB:
        case 0xE0: case 0xF0: case 0xE8: case 0xF8:
            return 2;
        default:
            return (op & 0xC7) == 0x06 || (op & 0xC7) == 0xC6 ? 2 : 1;
    }
}

Flow Instr::flow() const {
    if (cb) return {};
    const Cond cond = static_cast<Cond>(op >> 3 & 3);
    switch (op) {
        case 0x18: return {Flow::Jump, cond, relative()};
        case 0x20: case 0x28: case 0x30: case 0x38: return {Flow::JumpIf, cond, relative()};
        case 0xC3: return {Flow::Jump, cond, imm};
        case 0xC2: case 0xCA: case 0xD2: case 0xDA: return {Flow::JumpIf, cond, imm};
        case 0xCD: return {Flow::Call, cond, imm};
        case 0xC4: case 0xCC: case 0xD4: case 0xDC: return {Flow::CallIf, cond, imm};
        case 0xC9: return {Flow::Ret, cond, 0};
        case 0xD9: return {Flow::Reti, cond, 0};
        case 0xC0: case 0xC8: case 0xD0: case 0xD8: return {Flow::RetIf, cond, 0};
        case 0xE9: return {Flow::JumpHl, cond, 0};
        default: break;
    }
    if ((op & 0xC7) == 0xC7) return {Flow::Call, cond, static_cast<uint16_t>(op & 0x38)};
    if (length(op) == 0) return {Flow::Illegal, cond, 0};
    return {};
}

std::string Instr::text(const std::function<std::string(uint16_t)>& label) const {
    static constexpr const char* R8[] = {"b", "c", "d", "e", "h", "l", "[hl]", "a"};
    static constexpr const char* R16[] = {"bc", "de", "hl", "sp"};
    static constexpr const char* ALU[] = {"add a,", "adc a,", "sub", "sbc a,", "and", "xor", "or", "cp"};
    static constexpr const char* CC[] = {"nz", "z", "nc", "c"};
    static constexpr const char* ROT[] = {"rlc", "rrc", "rl", "rr", "sla", "sra", "swap", "srl"};
    static constexpr const char* BITS[] = {"", "bit", "res", "set"};
    const int y = op >> 3 & 7, z = op & 7;
    if (cb) {
        if (op >> 6 == 0) return std::format("{} {}", ROT[y], R8[z]);
        return std::format("{} {}, {}", BITS[op >> 6], y, R8[z]);
    }
    const char* pair = R16[op >> 4 & 3];
    auto displacement = [this] {
        const int v = static_cast<int8_t>(imm);
        return v < 0 ? std::format("-${:02X}", -v) : std::format("${:02X}", v);
    };
    switch (op) {
        case 0x00: return "nop";
        case 0x08: return std::format("ld [${:04X}], sp", imm);
        // The byte after `stop` is not used. Show it if it is not the usual 0.
        case 0x10: return imm == 0 ? "stop" : std::format("stop ${:02X}", imm);
        case 0x18: return "jr " + label(relative());
        case 0x20: case 0x28: case 0x30: case 0x38: return std::format("jr {}, {}", CC[y - 4], label(relative()));
        case 0x01: case 0x11: case 0x21: case 0x31: return std::format("ld {}, ${:04X}", pair, imm);
        case 0x09: case 0x19: case 0x29: case 0x39: return std::format("add hl, {}", pair);
        case 0x02: return "ld [bc], a";
        case 0x12: return "ld [de], a";
        case 0x22: return "ld [hl+], a";
        case 0x32: return "ld [hl-], a";
        case 0x0A: return "ld a, [bc]";
        case 0x1A: return "ld a, [de]";
        case 0x2A: return "ld a, [hl+]";
        case 0x3A: return "ld a, [hl-]";
        case 0x03: case 0x13: case 0x23: case 0x33: return std::format("inc {}", pair);
        case 0x0B: case 0x1B: case 0x2B: case 0x3B: return std::format("dec {}", pair);
        case 0x07: return "rlca";
        case 0x0F: return "rrca";
        case 0x17: return "rla";
        case 0x1F: return "rra";
        case 0x27: return "daa";
        case 0x2F: return "cpl";
        case 0x37: return "scf";
        case 0x3F: return "ccf";
        case 0x76: return "halt";
        case 0xC0: case 0xC8: case 0xD0: case 0xD8: return std::format("ret {}", CC[y]);
        case 0xC9: return "ret";
        case 0xD9: return "reti";
        case 0xC3: return "jp " + label(imm);
        case 0xC2: case 0xCA: case 0xD2: case 0xDA: return std::format("jp {}, {}", CC[y], label(imm));
        case 0xCD: return "call " + label(imm);
        case 0xC4: case 0xCC: case 0xD4: case 0xDC: return std::format("call {}, {}", CC[y], label(imm));
        case 0xE9: return "jp hl";
        case 0xC1: case 0xD1: case 0xE1: return std::format("pop {}", pair);
        case 0xF1: return "pop af";
        case 0xC5: case 0xD5: case 0xE5: return std::format("push {}", pair);
        case 0xF5: return "push af";
        case 0xE0: return std::format("ldh [$FF{:02X}], a", imm);
        case 0xF0: return std::format("ldh a, [$FF{:02X}]", imm);
        case 0xE2: return "ldh [c], a";
        case 0xF2: return "ldh a, [c]";
        case 0xEA: return std::format("ld [${:04X}], a", imm);
        case 0xFA: return std::format("ld a, [${:04X}]", imm);
        case 0xE8: return "add sp, " + displacement();
        case 0xF8: return "ld hl, sp + " + displacement();
        case 0xF9: return "ld sp, hl";
        case 0xF3: return "di";
        case 0xFB: return "ei";
        default: break;
    }
    if (op < 0x40) {
        if (z == 4) return std::format("inc {}", R8[y]);
        if (z == 5) return std::format("dec {}", R8[y]);
        return std::format("ld {}, ${:02X}", R8[y], imm);
    }
    if (op < 0x80) return std::format("ld {}, {}", R8[y], R8[z]);
    if (op < 0xC0) return std::format("{} {}", ALU[y], R8[z]);
    if (z == 6) return std::format("{} ${:02X}", ALU[y], imm);
    if (z == 7) return std::format("rst ${:02X}", op & 0x38);
    return std::format("db ${:02X} ; illegal", op);
}

}  // namespace gblanes
