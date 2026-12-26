#include "sat.hpp"

#include <algorithm>
#include <utility>

namespace gblanes {

Sat::Sat() {
    // Variable 0 is always true.
    fresh();
    require(TRUE);
}

Sat::Lit Sat::fresh() {
    const Lit x = static_cast<Lit>(values.size() * 2);
    values.push_back(UNSET);
    wanted.push_back(NO);
    levels.push_back(0);
    reasons.push_back(NONE);
    activity.push_back(0);
    watches.resize(watches.size() + 2);
    return x;
}

Sat::Lit Sat::both(Lit a, Lit b) {
    if (a == FALSE || b == FALSE || a == no(b)) return FALSE;
    if (a == TRUE || a == b) return b;
    if (b == TRUE) return a;
    const Lit x = fresh();
    clause({no(x), a});
    clause({no(x), b});
    clause({x, no(a), no(b)});
    return x;
}

Sat::Lit Sat::differ(Lit a, Lit b) {
    if (a <= FALSE) return b ^ (a == TRUE ? 1 : 0);
    if (b <= FALSE) return a ^ (b == TRUE ? 1 : 0);
    if (a >> 1 == b >> 1) return a == b ? FALSE : TRUE;
    const Lit x = fresh();
    clause({no(x), a, b});
    clause({no(x), no(a), no(b)});
    clause({x, no(a), b});
    clause({x, a, no(b)});
    return x;
}

std::pair<Sat::Word, Sat::Lit> Sat::sum(const Word& a, const Word& b, Lit carry, int n) {
    Word out;
    out.fill(FALSE);
    for (int i = 0; i < n; i++) {
        const Lit one = differ(a[i], b[i]);
        out[i] = differ(one, carry);
        const Lit made = both(a[i], b[i]);
        const Lit passed = both(one, carry);
        carry = either(made, passed);
    }
    return {out, carry};
}

Sat::Lit Sat::any(const Word& a, int n) {
    std::vector<Lit> c;
    for (int i = 0; i < n; i++) {
        if (a[i] == TRUE) return TRUE;
        if (a[i] != FALSE) c.push_back(a[i]);
    }
    if (c.empty()) return FALSE;
    const Lit x = fresh();
    for (const Lit y : c) clause({x, no(y)});
    c.push_back(no(x));
    clause(std::move(c));
    return x;
}

void Sat::clause(std::vector<Lit> c) {
    // Only called before anything has been assumed.
    std::sort(c.begin(), c.end());
    c.erase(std::unique(c.begin(), c.end()), c.end());
    std::erase_if(c, [&](Lit x) { return value(x) == NO; });
    for (size_t i = 0; i < c.size(); i++) {
        if (value(c[i]) == YES || (i > 0 && c[i] == no(c[i - 1]))) return;
    }
    if (c.empty()) {
        broken = true;
    } else if (c.size() == 1) {
        assign(c[0], NONE);
        if (propagate() != NONE) broken = true;
    } else {
        clauses.push_back(std::move(c));
        watch(static_cast<uint32_t>(clauses.size() - 1));
    }
}

void Sat::watch(uint32_t c) {
    watches[clauses[c][0]].push_back(c);
    watches[clauses[c][1]].push_back(c);
}

void Sat::assign(Lit x, uint32_t reason) {
    values[x >> 1] = (x & 1) != 0 ? NO : YES;
    levels[x >> 1] = static_cast<uint32_t>(starts.size());
    reasons[x >> 1] = reason;
    trail.push_back(x);
}

uint32_t Sat::propagate() {
    while (done < trail.size()) {
        const Lit gone = no(trail[done++]);
        auto& list = watches[gone];
        size_t kept = 0;
        for (size_t i = 0; i < list.size(); i++) {
            const uint32_t id = list[i];
            auto& c = clauses[id];
            if (c[0] == gone) std::swap(c[0], c[1]);
            if (value(c[0]) == YES) {
                list[kept++] = id;
                continue;
            }
            const auto other = std::find_if(c.begin() + 2, c.end(), [&](Lit x) { return value(x) != NO; });
            if (other != c.end()) {
                std::swap(c[1], *other);
                watches[c[1]].push_back(id);
                continue;
            }
            list[kept++] = id;
            if (value(c[0]) == NO) {
                for (i++; i < list.size(); i++) list[kept++] = list[i];
                list.resize(kept);
                return id;
            }
            assign(c[0], id);
        }
        list.resize(kept);
    }
    return NONE;
}

void Sat::undo(size_t level) {
    if (starts.size() <= level) return;
    for (size_t i = trail.size(); i > starts[level]; i--) {
        const uint32_t v = trail[i - 1] >> 1;
        wanted[v] = values[v];
        values[v] = UNSET;
    }
    trail.resize(starts[level]);
    starts.resize(level);
    done = trail.size();
}

size_t Sat::learn(uint32_t conflict, std::vector<Lit>& out) {
    // Go back along the reasons until only one literal of this level is left.
    out.assign(1, TRUE);
    std::vector<char> seen(values.size());
    size_t open = 0, at = trail.size();
    Lit x = NONE;
    while (true) {
        for (const Lit y : clauses[conflict]) {
            const uint32_t v = y >> 1;
            if (y == x || seen[v] || levels[v] == 0) continue;
            seen[v] = 1;
            activity[v] += step;
            if (levels[v] == starts.size()) {
                open++;
            } else {
                out.push_back(y);
            }
        }
        do at--;
        while (!seen[trail[at] >> 1]);
        x = trail[at];
        if (--open == 0) break;
        conflict = reasons[x >> 1];
    }
    out[0] = no(x);
    size_t back = 0;
    for (size_t i = 1; i < out.size(); i++) {
        if (levels[out[i] >> 1] <= back) continue;
        back = levels[out[i] >> 1];
        std::swap(out[1], out[i]);
    }
    return back;
}

std::optional<bool> Sat::solve(uint32_t conflicts) {
    if (broken) return false;
    std::vector<Lit> learned;
    while (true) {
        if (const uint32_t conflict = propagate(); conflict != NONE) {
            if (starts.empty()) return false;
            if (conflicts-- == 0) return std::nullopt;
            const size_t back = learn(conflict, learned);
            undo(back);
            if (learned.size() == 1) {
                assign(learned[0], NONE);
            } else {
                clauses.push_back(learned);
                watch(static_cast<uint32_t>(clauses.size() - 1));
                assign(learned[0], static_cast<uint32_t>(clauses.size() - 1));
            }
            step *= 1.05;
            if (step > 1e100) {
                for (double& a : activity) a *= 1e-100;
                step *= 1e-100;
            }
            continue;
        }
        uint32_t best = NONE;
        for (uint32_t v = 0; v < values.size(); v++) {
            if (values[v] == UNSET && (best == NONE || activity[v] > activity[best])) best = v;
        }
        if (best == NONE) return true;
        starts.push_back(trail.size());
        assign(best * 2 + (wanted[best] == YES ? 0 : 1), NONE);
    }
}

}  // namespace gblanes
