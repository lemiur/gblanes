// Which results of a routine have an effect on the program.
//
// This goes backwards through the finished program, once nothing else changes any more. A
// register, a flag or a cell of work RAM or high RAM matters at some point if what it holds there
// can reach a branch, a computed jump, the address of a store, hardware, video memory, sprites, RAM
// of the cartridge, or the registers that switch banks and interrupts. A value that only goes into
// others that do not matter does not matter itself, however often it is read. So this looks for
// the smallest set of facts that is closed, starting from nothing.
//
// What a routine makes of the facts after its return is worked out once for each routine
// (`Work::made_of`), and every call uses that with the facts that matter after this very call. So a
// register that a routine saves and restores, or does not touch, only matters before the calls after
// which it is used. What matters after a routine returns is collected from all places that it
// returns to.
//
// That something does not matter is a claim, so whatever is not known counts as a reader of
// everything: jumps with an incomplete list of targets, returns to unknown places, code in RAM that is
// not certain, and reads through addresses of which nothing is known. Interrupts arrive wherever
// `State::arriving` says that they can. All else that the listing takes for granted is taken for
// granted here, too: a pointer leads where its values say, and a stack is in RAM.
//
// Two things are only taken for granted here, and the listing says so. Otherwise one unknown
// read in a handler would make everything matter, because the handler has saved the registers of
// the program. What other routines have saved on a stack is only read by a `pop` or `ret`, or at an
// address that is certainly on a stack: not by code that was not found, and not through a pointer
// that can lead elsewhere as well. "Other" is what lies above the return address, and what calls
// that are over have left below the stack pointer; what a routine has saved itself does count.
// And a stack does not grow into cells that the program uses for something else.

#pragma once

#include "analysis.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace gblanes {

/// What an instruction makes of what. Registers and flags have the bits of their numbers, `reg::A` to
/// `reg::FC`. The others stand for the bytes in memory that it reads and stores: the one at the
/// address, or the lower one of two, and the one behind it.
struct Wiring {
    static constexpr uint32_t READ = 1u << 11, READ_NEXT = 1u << 12, STORED = 1u << 13, STORED_NEXT = 1u << 14;
    struct Part {
        uint32_t to = 0, from = 0;
    };
    /// Everything it changes is in one of these. What it is made of does not count the address.
    std::array<Part, 4> parts;
    uint8_t count = 0;
    /// What decides where control goes, or where the stack is.
    uint32_t decides = 0;
    /// Where the address comes from.
    enum At : uint8_t { Nowhere, Bc, De, Hl, HighC, Operand, HighOperand, Push, Pop };
    At at = Nowhere;

    bool reads() const { return uses(READ | READ_NEXT, true); }
    bool stores() const { return uses(STORED | STORED_NEXT, false); }

private:
    bool uses(uint32_t bits, bool from) const;
};
const Wiring& wiring_of(const Instr& i);

class Liveness {
public:
    /// The analysis has to be finished.
    explicit Liveness(Analyzer& analyzer);

    /// Whether what routine `id` leaves in a register or cell can have an effect after it returns.
    bool matters(FuncId id, Key k) const;

private:
    struct Work;

    const Analyzer& a;
    /// By routine and fact. Nothing for a routine of which it is not known where it returns to.
    std::vector<std::vector<uint8_t>> after;
    /// The fact for each byte of work RAM, in all its banks, and of high RAM.
    std::vector<uint32_t> facts;
    /// Where computed addresses lead, in all scopes together.
    FxMap<E, Ranges> reaches;
};

}  // namespace gblanes
