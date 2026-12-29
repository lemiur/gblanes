// Sets of 16-bit numbers, stored as runs of neighbors. Pointers that walk over a
// buffer have thousands of values, but few runs.

#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

namespace gblanes {

/// The kinds of memory, by their last address.
constexpr uint16_t AREA_ENDS[] = {0x3FFF, 0x7FFF, 0x9FFF, 0xBFFF, 0xDFFF, 0xFDFF, 0xFE9F, 0xFEFF, 0xFF7F, 0xFFFF};

/// A pointer that can lead to more cells than this says nothing about any of them.
constexpr size_t MAX_REACH = 0x2000;
/// The same if its addresses are an estimate.
constexpr size_t MAX_GUESSED = 0x100;

/// Bits that all numbers of a set have in common: `x & mask == bits`. If those are the
/// lowest ones, the numbers have a fixed distance.
struct Common {
    uint16_t mask = 0, bits = 0;
    bool operator==(const Common&) const = default;
    bool has(uint32_t x) const { return (x & mask) == bits; }
    /// What two sets together have in common.
    Common with(const Common& o) const {
        const uint16_t both = static_cast<uint16_t>(mask & o.mask & ~(bits ^ o.bits));
        return {both, static_cast<uint16_t>(bits & both)};
    }
    /// Only as many of the lowest bits as are known without a gap.
    Common low() const {
        const uint16_t m = static_cast<uint16_t>((1u << std::countr_one(mask)) - 1);
        return {m, static_cast<uint16_t>(bits & m)};
    }
    /// How many of these numbers are below `end`.
    size_t below(uint32_t end) const {
        size_t n = 0;
        for (int i = 16; i >= 0; i--) {
            const uint32_t bit = 1u << i;
            if ((end & bit) == 0) continue;
            // The numbers that agree with `end` above this bit and have 0 here.
            const uint32_t above = end & ~(2 * bit - 1);
            if (((above ^ bits) & mask & ~(bit - 1)) == 0) n += size_t{1} << std::popcount(~uint32_t{mask} & (bit - 1));
        }
        return n;
    }
};

class Ranges {
public:
    struct Run {
        uint16_t first, last;
        bool operator==(const Run&) const = default;
        size_t size() const { return size_t{last} - first + 1; }
    };

    /// Some of the values are only an upper bound: a buffer was assumed to end
    /// where its kind of memory does.
    bool estimated = false;
    /// A table of pointers was only read as far as it seems to go, so values can be missing.
    bool cut = false;
    /// Whether nothing else is possible.
    bool certain() const { return !estimated && !cut; }

    Ranges() = default;
    explicit Ranges(uint16_t v) { add(v, v); }
    /// All numbers with this many bits.
    static Ranges all(uint32_t bits) {
        Ranges r;
        r.add(0, static_cast<uint16_t>((uint32_t{1} << bits) - 1));
        return r;
    }
    /// From values in any order.
    static Ranges of(std::vector<uint16_t> v) {
        std::sort(v.begin(), v.end());
        Ranges r;
        for (const uint16_t x : v) r.add(x, x);
        return r;
    }

    bool operator==(const Ranges&) const = default;
    /// The runs that all numbers are in. In a set that was made coarser, there can be
    /// numbers in a run that are not in the set.
    const std::vector<Run>& runs() const { return items; }
    /// What all numbers have in common.
    Common common() const {
        if (items.empty()) return kept;
        uint32_t differ = 0;
        for (const Run& r : items) {
            const uint32_t inside = r.first ^ r.last;
            differ |= inside == 0 ? 0 : 2 * std::bit_floor(inside) - 1;
            differ |= r.first ^ items.front().first;
        }
        const uint16_t mask = static_cast<uint16_t>(~differ);
        return {static_cast<uint16_t>(mask | kept.mask), static_cast<uint16_t>((items.front().first & mask) | kept.bits)};
    }
    /// Leave out what does not have these bits. The runs stay as they are.
    void restrict_to(const Common& c) {
        if (items.empty() || (c.mask & ~kept.mask) == 0) return;
        const Common own = common();
        if ((c.mask & ~own.mask) == 0) return;
        kept = {static_cast<uint16_t>(own.mask | c.mask), static_cast<uint16_t>(own.bits | c.bits)};
        recount();
    }
    size_t size() const { return count; }
    bool empty() const { return items.empty(); }
    uint16_t min() const { return items.front().first; }
    uint16_t max() const { return items.back().last; }

    bool contains(uint16_t x) const {
        const auto at = std::partition_point(items.begin(), items.end(), [&](const Run& r) { return r.last < x; });
        return at != items.end() && at->first <= x && kept.has(x);
    }
    std::vector<uint16_t> list() const {
        std::vector<uint16_t> v;
        v.reserve(count);
        for (const Run& r : items) {
            for (uint32_t x = r.first; x <= r.last; x++) {
                if (kept.has(x)) v.push_back(static_cast<uint16_t>(x));
            }
        }
        return v;
    }

    /// Add a run that starts no earlier than the last one. Not for sets that were made
    /// coarser.
    void add(uint16_t first, uint16_t last) {
        if (items.empty() || first > uint32_t{items.back().last} + 1) {
            items.push_back({first, last});
            count += items.back().size();
        } else if (last > items.back().last) {
            count += size_t{last} - items.back().last;
            items.back().last = last;
        }
    }
    void merge(const Ranges& o) {
        const bool guess = estimated || o.estimated, less = cut || o.cut;
        if (o.empty()) {
            estimated = guess;
            cut = less;
            return;
        }
        if (empty()) {
            *this = o;
            estimated = guess;
            cut = less;
            return;
        }
        const Common both = kept.mask != 0 || o.kept.mask != 0 ? common().with(o.common()) : Common{};
        kept = {};
        std::vector<Run> all;
        all.reserve(items.size() + o.items.size());
        std::merge(items.begin(), items.end(), o.items.begin(), o.items.end(), std::back_inserter(all),
                   [](const Run& a, const Run& b) { return a.first < b.first; });
        items.clear();
        count = 0;
        for (const Run& r : all) add(r.first, r.last);
        restrict_to(both);
        estimated = guess;
        cut = less;
    }
    /// Add runs in any order; they may reach beyond 16 bits, where they wrap.
    void add_all(std::vector<std::pair<uint32_t, uint32_t>> more) {
        std::vector<Run> flat;
        for (auto [a, b] : more) {
            if (b - a >= 0xFFFF) {
                flat.push_back({0, 0xFFFF});
                continue;
            }
            const uint16_t x = static_cast<uint16_t>(a), y = static_cast<uint16_t>(b);
            if (x <= y) {
                flat.push_back({x, y});
            } else {
                flat.push_back({x, 0xFFFF});
                flat.push_back({0, y});
            }
        }
        std::sort(flat.begin(), flat.end(), [](const Run& a, const Run& b) { return a.first < b.first; });
        Ranges r;
        for (const Run& x : flat) r.add(x.first, x.last);
        merge(r);
    }
    /// Close small gaps until there are at most `max` runs.
    void coarsen(size_t max) {
        if (items.size() <= max) return;
        const Common before = common();
        kept = {};
        for (uint32_t gap = 2; items.size() > max; gap *= 2) {
            std::vector<Run> old = std::move(items);
            items.clear();
            count = 0;
            for (const Run& r : old) {
                if (!items.empty() && uint32_t{r.first} - items.back().last <= gap) {
                    count += size_t{r.last} - items.back().last;
                    items.back().last = r.last;
                } else {
                    add(r.first, r.last);
                }
            }
        }
        restrict_to(before);
    }

    /// Only what is also in one of the areas of memory in `mask`.
    void clip(uint16_t mask);
    /// Whether these addresses are few enough that a store to one of them counts as a
    /// store that can hit each of them. The listing says that others do not count.
    bool few() const { return count <= (certain() ? MAX_REACH : MAX_GUESSED); }
    /// Whether a store there says something about which interrupts are enabled: not if it is an
    /// estimate, and not if it could be on every register of the hardware. No program stores the
    /// same thing in all of them, so then nothing is known about the lower half of the address.
    bool can_enable() const {
        constexpr uint32_t FIRST = 0xFF00, LAST = 0xFFFF;
        if (!certain()) return false;
        for (uint32_t x = FIRST; x <= LAST; x++) {
            if (!contains(static_cast<uint16_t>(x))) return true;
        }
        return false;
    }
    /// The areas of memory these addresses are in, one bit for each.
    uint16_t areas() const;
    /// Whether these addresses go on from work RAM into its copy, for more than a page. Where a loop
    /// starts and how often it runs are counted apart, and most of them add up to too much then.
    /// A store does not count as one that can hit the copy in that case, and the listing says so.
    bool leaves_work_ram() const { return in_page(0xDF) && in_page(0xE0) && in_page(0xE1); }

private:
    bool in_page(uint32_t page) const {
        const uint32_t first = page << 8, last = first | 0xFF;
        auto r = std::partition_point(items.begin(), items.end(), [&](const Run& x) { return x.last < first; });
        for (; r != items.end() && r->first <= last; ++r) {
            for (uint32_t x = std::max<uint32_t>(first, r->first); x <= std::min<uint32_t>(last, r->last); x++) {
                if (kept.has(static_cast<uint16_t>(x))) return true;
            }
        }
        return false;
    }

    std::vector<Run> items;
    size_t count = 0;
    /// Holds for all numbers, besides what the runs say.
    Common kept;

    void recount() {
        count = 0;
        std::erase_if(items, [&](const Run& r) {
            const size_t n = kept.below(uint32_t{r.last} + 1) - kept.below(r.first);
            count += n;
            return n == 0;
        });
    }
};

inline uint16_t Ranges::areas() const {
    uint16_t mask = 0;
    uint32_t start = 0;
    for (size_t i = 0; i < std::size(AREA_ENDS); i++) {
        const auto at = std::partition_point(items.begin(), items.end(), [&](const Run& r) { return r.last < start; });
        if (at != items.end() && at->first <= AREA_ENDS[i]) mask = static_cast<uint16_t>(mask | 1u << i);
        start = uint32_t{AREA_ENDS[i]} + 1;
    }
    return mask;
}

inline void Ranges::clip(uint16_t mask) {
    if ((areas() & ~mask) == 0) return;
    Ranges r;
    r.estimated = estimated;
    r.cut = cut;
    uint32_t start = 0;
    for (size_t i = 0; i < std::size(AREA_ENDS); i++) {
        const uint32_t end = AREA_ENDS[i];
        for (const Run& x : items) {
            if ((mask >> i & 1) == 0 || x.last < start || x.first > end) continue;
            r.add(static_cast<uint16_t>(std::max<uint32_t>(x.first, start)), static_cast<uint16_t>(std::min<uint32_t>(x.last, end)));
        }
        start = end + 1;
    }
    r.restrict_to(kept);
    *this = std::move(r);
}

}  // namespace gblanes
