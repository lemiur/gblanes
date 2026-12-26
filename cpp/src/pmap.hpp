// Persistent map from memory cells to their contents (big-endian Patricia trie).
//
// Every scope, edge and call site keeps a snapshot of virtual memory, so
// snapshots have to be cheap to copy, and two snapshots with a common history
// have to be cheap to compare. Both follow from structural sharing: equal
// subtrees can be skipped by comparing their numbers.
//
// Neighboring cells often hold the same thing: memory that was cleared, or a
// buffer about which the same paths disagree. Such a run is stored once for each
// block of 2^n cells it covers. For that, a cell can hold either a tree or "the
// symbol that this owner gives to this very cell", which reads the same for every
// cell of the run although each has a symbol of its own.
//
// The shape of the trie depends only on its contents: blocks are always as large
// as they can be. Nodes live in one pool on disk (see disk.hpp).

#pragma once

#include "disk.hpp"

#include <bit>
#include <cstdint>
#include <optional>
#include <utility>

namespace gblanes {

/// What a cell holds.
struct Content {
    /// 0 for a tree, otherwise which kind of symbol of its own.
    uint32_t kind = 0;
    /// The tree, or the owner of the symbol.
    uint32_t id = 0;
    bool operator==(const Content&) const = default;
};

class PMap {
public:
    using Maybe = std::optional<Content>;

    PMap() = default;
    PMap(const PMap& o) : root(o.root) { hold(root); }
    PMap(PMap&& o) noexcept : root(std::exchange(o.root, 0)) {}
    PMap& operator=(PMap o) noexcept {
        std::swap(root, o.root);
        return *this;
    }
    ~PMap() { drop(root); }

    bool empty() const { return root == 0; }
    Maybe get(uint32_t key) const;
    bool contains(uint32_t key) const { return get(key).has_value(); }
    /// Fill the block of `2^size` cells at `key`, which must be aligned.
    void put(uint32_t key, int size, Content c);
    void insert(uint32_t key, Content c) { put(key, 0, c); }
    void erase(uint32_t key, int size = 0);
    /// Put everything in `other` on top of this map.
    void overlay(const PMap& other);

    /// Call `f(key, size, content)` for every block, in key order.
    template <class F>
    void each(F&& f) const {
        if (root) each(view(root), f);
    }
    /// Call `f(key, size, content or nothing)` for every part of one block.
    template <class F>
    void within(uint32_t key, int size, F&& f) const {
        if (root) {
            within(view(root), key, size, f);
        } else {
            f(key, size, Maybe());
        }
    }
    /// Call `f(key, size, here, there)` for every block whose content differs.
    template <class F>
    void diff(const PMap& other, F&& f) const {
        if (root == other.root) return;
        if (root && other.root) {
            diff(view(root), view(other.root), false, f);
        } else if (root) {
            each([&](uint32_t k, int n, Content c) { f(k, n, Maybe(c), Maybe()); });
        } else {
            other.each([&](uint32_t k, int n, Content c) { f(k, n, Maybe(), Maybe(c)); });
        }
    }

    bool operator==(const PMap& other) const { return same(root, other.root); }

    /// The cells from `$80000000` on.
    PMap upper() const {
        PMap m;
        if (!root) return m;
        const Node& n = nodes[root];
        m.root = n.extent() == 32 ? n.b : (n.key >> 31) != 0 ? root : 0;
        hold(m.root);
        return m;
    }

    /// Nodes in use, for all maps together.
    static size_t live_nodes();

private:
    /// Number of a node in the pool; 0 is none.
    using Id = uint32_t;

    struct Node {
        /// Stays at its maximum once it gets there; such a node is never freed.
        uint32_t refs : 26;
        /// Below 32: a block of `2^shape` cells. Otherwise a branch on bit
        /// `shape - 32`.
        uint32_t shape : 6;
        /// First cell of the block, or the bits all keys of a branch share.
        uint32_t key;
        /// The content of a block, or the children of a branch.
        uint32_t a, b;

        bool block() const { return shape < 32; }
        /// The node covers keys that agree on all bits from this one up.
        int extent() const { return block() ? static_cast<int>(shape) : static_cast<int>(shape) - 31; }
        Content content() const { return {a, b}; }
    };
    static constexpr uint32_t STUCK = (1u << 26) - 1;

    /// A node, or part of a block.
    struct View {
        Id id;
        uint32_t key;
        int extent;
        bool block;
        Content content;
        Id left, right;
    };

    Id root = 0;

    static Node* nodes;
    static View view(Id id) {
        const Node& n = nodes[id];
        if (n.block()) return {id, n.key, n.extent(), true, n.content(), 0, 0};
        return {id, n.key, n.extent(), false, {}, n.a, n.b};
    }
    /// The left or right half of what a node covers.
    static View half(const View& v, bool right) {
        if (!v.block) return view(right ? v.right : v.left);
        return {0, v.key | (right ? 1u << (v.extent - 1) : 0), v.extent - 1, true, v.content, 0, 0};
    }
    /// `key` without its low `extent` bits.
    static uint32_t prefix(uint32_t key, int extent) {
        return static_cast<uint32_t>(uint64_t{key} >> extent << extent);
    }
    static bool side(uint32_t key, int extent) { return (key >> (extent - 1) & 1) != 0; }

    static void hold(Id id) {
        if (id && nodes[id].refs != STUCK) nodes[id].refs++;
    }
    static void drop(Id id) {
        if (id && nodes[id].refs != STUCK && --nodes[id].refs == 0) free(id);
    }
    static void free(Id id);
    static Id fresh(uint32_t shape, uint32_t key, uint32_t a, uint32_t b);

    // These return a node that the caller owns one reference to, and take over
    // the references they are given as `Id`.
    static Id block(uint32_t key, int size, Content c) {
        return fresh(static_cast<uint32_t>(size), key, c.kind, c.id);
    }
    static Id own(const View& v);
    static Id branch(uint32_t key, int extent, Id left, Id right);
    static Id join(uint32_t k1, Id n1, uint32_t k2, Id n2);
    static Id put(const View& v, uint32_t key, int size, Content c);
    static Id erase(const View& v, uint32_t key, int size);
    static Id merge(const View& a, const View& b);
    static bool same(Id a, Id b);

    template <class F>
    static void each(const View& v, F& f) {
        if (v.block) {
            f(v.key, v.extent, v.content);
        } else {
            each(view(v.left), f);
            each(view(v.right), f);
        }
    }

    template <class F>
    static void within(const View& v, uint32_t key, int size, F& f) {
        if (v.extent <= size) {
            if (prefix(v.key, size) != key) return f(key, size, Maybe());
            if (v.extent == size) {
                if (v.block) return f(key, size, Maybe(v.content));
                within(view(v.left), key, size - 1, f);
                within(view(v.right), key | 1u << (size - 1), size - 1, f);
                return;
            }
            const bool right = side(v.key, size);
            const uint32_t other = key | (right ? 0 : 1u << (size - 1));
            if (right) f(other, size - 1, Maybe());
            within(v, key | (right ? 1u << (size - 1) : 0), size - 1, f);
            if (!right) f(other, size - 1, Maybe());
            return;
        }
        if (prefix(key, v.extent) != v.key) return f(key, size, Maybe());
        if (v.block) return f(key, size, Maybe(v.content));
        within(view(side(key, v.extent) ? v.right : v.left), key, size, f);
    }

    /// `flip` means that `a` and `b` were exchanged on the way here.
    template <class F>
    static void diff(const View& a, const View& b, bool flip, F& f) {
        if (a.id && a.id == b.id) return;
        const auto emit = [&](uint32_t k, int n, Maybe x, Maybe y) { flip ? f(k, n, y, x) : f(k, n, x, y); };
        const auto only_a = [&](uint32_t k, int n, Content c) { emit(k, n, Maybe(c), Maybe()); };
        const auto only_b = [&](uint32_t k, int n, Content c) { emit(k, n, Maybe(), Maybe(c)); };
        if (a.extent == b.extent && a.key == b.key) {
            if (a.block && b.block) {
                if (!(a.content == b.content)) emit(a.key, a.extent, a.content, b.content);
                return;
            }
            diff(half(a, false), half(b, false), flip, f);
            diff(half(a, true), half(b, true), flip, f);
        } else if (a.extent > b.extent && prefix(b.key, a.extent) == a.key) {
            const bool right = side(b.key, a.extent);
            diff(half(a, right), b, flip, f);
            each(half(a, !right), only_a);
        } else if (b.extent > a.extent && prefix(a.key, b.extent) == b.key) {
            diff(b, a, !flip, f);
        } else {
            each(a, only_a);
            each(b, only_b);
        }
    }
};

}  // namespace gblanes
