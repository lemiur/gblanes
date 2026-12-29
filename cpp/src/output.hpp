// Annotated disassembly, JSON and summary.

#pragma once

#include "analysis.hpp"
#include "liveness.hpp"

#include <ostream>

namespace gblanes {

/// Hardware register names from the Pan Docs.
const char* hardware(uint16_t a);
/// The register pair an instruction uses as an address: 0 BC, 1 DE, 2 HL.
std::optional<int> pair_used(const Instr& i);

class Report {
public:
    /// The report refers to the analyzer, which must not change afterwards.
    explicit Report(Analyzer& analyzer);

    void disassembly(std::ostream& to) const;
    void json(std::ostream& to) const;
    std::string summary() const;
    /// The names of all routines and jump targets, one `bb:aaaa name` per line.
    void symbol_file(std::ostream& to) const;
    /// The graph the analysis ended with, for other programs: scopes, what their symbols
    /// stand for, what routines return, and the trees, each of them once.
    void graph(std::ostream& to) const;

private:
    struct Stored {
        Key key;
        E e;
    };
    using Written = std::vector<Stored>;

    /// What one instruction stored: by register, and as pairs where the
    /// instruction works on a pair.
    struct Effects {
        Written writes, shown;
        Cause cond;
        /// The address it uses, if that comes from registers and is known.
        std::optional<uint16_t> used;
        /// The same if it is not known.
        std::optional<E> address;
        /// Handlers that can run while a `halt` waits, one bit for each.
        uint8_t waits_for = 0;
    };
    /// The same, with the lists in `stored`: first the writes, then what is shown.
    struct Kept {
        uint64_t first;
        uint32_t writes, shown;
        E cond;
        bool conditional, wanted;
    };
    /// Neighboring cells with the same contents, one for each source.
    struct Run {
        Key first, last;
        std::vector<PMap::Maybe> contents;
    };

    /// A loop in the final graph.
    struct LoopInfo {
        FuncId func;
        ScopeId header;
        FlatSet<ScopeId> body;
        std::optional<uint32_t> iterations;
    };

    /// Where an instruction that uses a computed address can read or write.
    struct Lead {
        std::set<std::string> addresses;
        Ranges reach;
        bool reads = false, writes = false, unknown = false;
        /// Whether it is always the same address.
        bool only() const { return !unknown && reach.certain() && reach.size() == 1; }
    };
    /// Whether an instruction is run, as far as that is known. The first one is the best.
    enum class Chance : uint8_t { Certain, Guess, Never };
    /// What the callers of a routine leave in a group of registers or cells.
    struct Inputs {
        std::vector<std::string> names, values;
    };

    /// Where an instruction was decoded: scope, and index in it.
    using Code = std::map<Loc, std::pair<ScopeId, size_t>>;

    const Analyzer& a;
    std::vector<ScopeId> live;
    DiskArray<Stored> stored;
    DiskArray<Kept> effects;
    /// Where the effects of a scope's first instruction are.
    FxMap<ScopeId, uint64_t> first_effect;
    /// The symbols the code uses, and the registers those come from, with their
    /// possible definitions: the first one's place in `alternatives`, and how many
    /// there are.
    FxMap<E, std::pair<uint64_t, uint32_t>> symbols;
    DiskArray<E> alternatives;
    /// The same symbols in order.
    std::vector<E> symbol_order;
    /// The cells the code reads.
    PMap read;
    /// Those that belong to a scope, by scope.
    FxMap<ScopeId, std::vector<E>> merged;
    /// The inputs among them, by routine.
    std::vector<std::vector<E>> inputs;
    std::map<Loc, Lead> leads;
    /// Instructions that read a cell whose content is only known if a certain store missed
    /// it: one that can go anywhere, and came after the cell was written.
    std::map<Loc, Loc> relies_on;
    /// By instruction in RAM: where code that is only a guess would store something over it.
    std::map<Loc, std::set<Loc>> guessed_stores;
    /// Stores through pointers that can reach the return addresses on the stack.
    std::vector<Loc> stack_stores;
    /// Where the program waits for handlers that are taken to restore these registers, although
    /// a guess says otherwise.
    std::map<Loc, uint32_t> trusts;
    /// Stores like that.
    std::map<Loc, uint16_t> wild_stores;
    /// The cells that some instruction stores to through an address that is always the same, and
    /// these instructions. Hardware registers are among them.
    std::map<uint16_t, std::set<std::pair<Chance, Loc>>> globals;
    /// Instructions that load the address of a cell with a name into a pair of registers, and this
    /// address. In RAM the same instruction can have several operands.
    std::set<std::pair<Loc, uint16_t>> addresses;
    std::vector<LoopInfo> loops;
    std::vector<JumpId> jumps;
    /// Instructions in RAM that are not always the same, or not certain (`JumpKind::Code`).
    std::vector<JumpId> uncertain;
    /// Every instruction of the scopes that can run, by place. One that belongs to a routine
    /// walked inside its callers is there once for each copy.
    std::vector<std::tuple<Loc, ScopeId, uint32_t>> places;
    /// Which results of routines have an effect. How many registers, flags and cells they are, first
    /// all of them and then only those that do.
    std::optional<Liveness> liveness;
    std::array<size_t, 3> all_results{}, used_results{};

    static std::vector<Effects> replay(Analyzer& a, ScopeId s);
    static std::vector<E> definitions(Analyzer& a, E sym);
    void find_assumptions();
    void find_globals();
    void find_addresses();
    bool is_address(ScopeId s, size_t n) const;
    void find_stack_stores();
    void find_waits(Analyzer& analyzer);
    void find_guessed_stores();
    void trust(Loc at, uint8_t handlers);
    void find_unused_results(Analyzer& analyzer);

    const Kept& effects_of(ScopeId s, size_t n) const { return effects[*first_effect.get(s) + n]; }
    std::span<const Stored> writes(const Kept& k) const { return {stored.data() + k.first, k.writes}; }
    std::span<const Stored> shown(const Kept& k) const { return {stored.data() + k.first + k.writes, k.shown}; }
    std::span<const E> definitions_of(E sym) const {
        const auto [first, count] = *symbols.get(sym);
        return {alternatives.data() + first, count};
    }

    std::string cond(std::pair<E, bool> c, FuncId within) const;
    std::optional<std::string> end_text(ScopeId s) const;
    /// A place from where control could come back. `code`: because it is not certain what is there.
    struct WayOut {
        Loc at;
        bool code;
    };
    std::optional<WayOut> way_out(ScopeId s) const;
    std::vector<std::string> lane_ends() const;
    Code code() const;
    std::string values(E e, FuncId within, size_t max) const;
    void gap(std::string& out, Loc from, std::optional<Loc> to) const;
    void scope_header(std::string& out, ScopeId s, Loc l, std::optional<FuncId> routine, const std::string& label,
                      bool first) const;
    std::string name(const Run& r) const;
    std::string run_text(const Run& r, const PMap::Maybe& c, FuncId func, FuncId within) const;
    std::vector<Run> runs(const PMap& where, const std::vector<const PMap*>& sources) const;
    Written results(FuncId id) const;
    PMap known_cells(FuncId id) const;
    std::vector<Run> cell_results(FuncId id) const;
    std::vector<Inputs> inputs_of(FuncId id) const;
    std::string lead_text(const Lead& lead, size_t max) const;
    auto copies_of(Loc l) const {
        const auto less = [](const auto& x, Loc y) { return std::get<0>(x) < y; };
        const auto from = std::lower_bound(places.begin(), places.end(), l, less);
        return std::span(from, std::lower_bound(from, places.end(), l + 1, less));
    }
    std::vector<std::string> claims(ScopeId s, size_t n) const;
    std::vector<Loc> leaves_for(ScopeId s, size_t n) const;
    bool copies_differ(ScopeId s, size_t n) const;
    std::string instr_note(ScopeId s, size_t n) const;
    std::string address_name(uint16_t at) const;
    std::string with_names(std::string_view text, std::set<uint16_t>& used) const;
    std::string with_names(std::string text, const Instr& i, std::set<uint16_t>& used) const;
    std::string definitions_of_names(const std::set<uint16_t>& used) const;
};

}  // namespace gblanes
