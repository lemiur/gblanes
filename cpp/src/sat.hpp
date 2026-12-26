// A small solver for formulas in conjunctive normal form, and circuits built on it. It
// learns a clause from every conflict, which is what lets it show that something is
// impossible without trying all values.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace gblanes {

class Sat {
public:
    /// A variable times two, plus one if it is negated.
    using Lit = uint32_t;
    static constexpr Lit TRUE = 0, FALSE = 1;
    /// A number, lowest bit first.
    using Word = std::array<Lit, 16>;

    Sat();

    Lit fresh();
    static Lit no(Lit x) { return x ^ 1; }
    Lit both(Lit a, Lit b);
    Lit either(Lit a, Lit b) { return no(both(no(a), no(b))); }
    Lit differ(Lit a, Lit b);
    /// Sum and carry of `n` bits.
    std::pair<Word, Lit> sum(const Word& a, const Word& b, Lit carry, int n);
    Lit any(const Word& a, int n);

    void require(Lit x) { clause({x}); }
    void clause(std::vector<Lit> c);

    /// Whether all clauses can hold at once. Nothing if that takes more than `conflicts`
    /// attempts.
    std::optional<bool> solve(uint32_t conflicts);
    size_t size() const { return values.size(); }

private:
    static constexpr uint32_t NONE = UINT32_MAX;
    enum Value : int8_t { UNSET = -1, NO = 0, YES = 1 };

    std::vector<std::vector<Lit>> clauses;
    /// By literal: the clauses to look at when it becomes false.
    std::vector<std::vector<uint32_t>> watches;
    std::vector<int8_t> values, wanted;
    std::vector<uint32_t> levels, reasons;
    std::vector<double> activity;
    std::vector<Lit> trail;
    std::vector<size_t> starts;
    size_t done = 0;
    double step = 1;
    bool broken = false;

    int8_t value(Lit x) const {
        const int8_t v = values[x >> 1];
        return v == UNSET ? static_cast<int8_t>(UNSET) : static_cast<int8_t>(v ^ static_cast<int8_t>(x & 1));
    }
    void assign(Lit x, uint32_t reason);
    uint32_t propagate();
    void undo(size_t level);
    /// Learn from a conflict. Returns the level to go back to.
    size_t learn(uint32_t conflict, std::vector<Lit>& out);
    void watch(uint32_t c);
};

}  // namespace gblanes
