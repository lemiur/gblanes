// An ordered set in one sorted vector. The sets here are small and are walked far
// more often than they change.

#pragma once

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>
#include <vector>

namespace gblanes {

template <class T>
void sort_unique(std::vector<T>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}

template <class C, class T>
bool contains(const C& c, const T& x) {
    return std::find(std::begin(c), std::end(c), x) != std::end(c);
}

template <class T>
class FlatSet {
    std::vector<T> v;

public:
    FlatSet() = default;
    /// From values in any order.
    explicit FlatSet(std::vector<T> items) : v(std::move(items)) { sort_unique(v); }

    size_t size() const { return v.size(); }
    bool empty() const { return v.empty(); }
    void clear() { v.clear(); }
    auto begin() const { return v.begin(); }
    auto end() const { return v.end(); }
    bool operator==(const FlatSet&) const = default;

    bool contains(const T& x) const { return std::binary_search(v.begin(), v.end(), x); }

    /// Returns whether it is new.
    bool insert(const T& x) {
        auto at = std::lower_bound(v.begin(), v.end(), x);
        if (at != v.end() && *at == x) return false;
        v.insert(at, x);
        return true;
    }
    /// Add values that are already sorted.
    void merge(const std::vector<T>& sorted) {
        if (sorted.empty()) return;
        std::vector<T> out;
        out.reserve(v.size() + sorted.size());
        std::set_union(v.begin(), v.end(), sorted.begin(), sorted.end(), std::back_inserter(out));
        v = std::move(out);
    }
    bool erase(const T& x) {
        auto at = std::lower_bound(v.begin(), v.end(), x);
        if (at == v.end() || *at != x) return false;
        v.erase(at);
        return true;
    }
};

}  // namespace gblanes
