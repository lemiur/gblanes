#include "pmap.hpp"

#include "rom.hpp"

namespace gblanes {

namespace {

/// Freed nodes are linked through their first child.
uint32_t free_list = 0;
size_t in_use = 0;

}  // namespace

PMap::Node* PMap::nodes = nullptr;

size_t PMap::live_nodes() { return in_use; }

PMap::Id PMap::fresh(uint32_t shape, uint32_t key, uint32_t a, uint32_t b) {
    // Never destroyed, so that maps in static storage can outlive it.
    static auto& pool = *new DiskArray<Node>;
    Id id = free_list;
    if (id) {
        free_list = nodes[id].a;
    } else {
        if (pool.empty()) pool.push_back({});
        if (pool.size() > UINT32_MAX) throw Error{"too many different memory contents"};
        id = static_cast<Id>(pool.size());
        pool.push_back({});
        nodes = pool.data();
    }
    Node& n = nodes[id];
    n.refs = 1;
    n.shape = shape & 63;
    n.key = key;
    n.a = a;
    n.b = b;
    in_use++;
    return id;
}

void PMap::free(Id id) {
    Node& n = nodes[id];
    const Id left = n.a, right = n.b;
    const bool leaf = n.block();
    n.a = free_list;
    free_list = id;
    in_use--;
    if (leaf) return;
    drop(left);
    drop(right);
}

/// A reference to a node, which has to be made first if this is part of a block.
PMap::Id PMap::own(const View& v) {
    if (!v.id) return block(v.key, v.extent, v.content);
    hold(v.id);
    return v.id;
}

/// A node for two halves. If both are full blocks with the same content, that is
/// one larger block.
PMap::Id PMap::branch(uint32_t key, int extent, Id left, Id right) {
    const Node &l = nodes[left], &r = nodes[right];
    const int half = extent - 1;
    if (half < 31 && l.block() && r.block() && l.extent() == half && r.extent() == half &&
        l.content() == r.content()) {
        const Content c = l.content();
        drop(left);
        drop(right);
        return block(key, extent, c);
    }
    return fresh(static_cast<uint32_t>(extent) + 31, key, left, right);
}

/// Two nodes that do not overlap.
PMap::Id PMap::join(uint32_t k1, Id n1, uint32_t k2, Id n2) {
    const int extent = static_cast<int>(std::bit_width(k1 ^ k2));
    if (side(k1, extent)) std::swap(n1, n2);
    return branch(prefix(k1, extent), extent, n1, n2);
}

PMap::Id PMap::put(const View& v, uint32_t key, int size, Content c) {
    if (v.extent <= size) {
        if (prefix(v.key, size) != key) return join(key, block(key, size, c), v.key, own(v));
        if (v.block && v.extent == size && v.content == c) return own(v);
        return block(key, size, c);
    }
    if (prefix(key, v.extent) != v.key) return join(key, block(key, size, c), v.key, own(v));
    if (v.block && v.content == c) return own(v);
    const bool right = side(key, v.extent);
    const View old = half(v, right);
    const Id made = put(old, key, size, c);
    if (made == old.id) {
        drop(made);
        return own(v);
    }
    const Id other = own(half(v, !right));
    return right ? branch(v.key, v.extent, other, made) : branch(v.key, v.extent, made, other);
}

/// 0 if nothing is left.
PMap::Id PMap::erase(const View& v, uint32_t key, int size) {
    if (v.extent <= size) return prefix(v.key, size) == key ? 0 : own(v);
    if (prefix(key, v.extent) != v.key) return own(v);
    const bool right = side(key, v.extent);
    const View old = half(v, right);
    const Id left = erase(old, key, size);
    if (!left) return own(half(v, !right));
    if (left == old.id) {
        drop(left);
        return own(v);
    }
    const Id other = own(half(v, !right));
    return right ? branch(v.key, v.extent, other, left) : branch(v.key, v.extent, left, other);
}

/// All of `a` with `b` on top. Reuses whole subtrees of either wherever it can,
/// so that maps built from the same parts keep comparing quickly.
PMap::Id PMap::merge(const View& a, const View& b) {
    if (a.id && a.id == b.id) return own(b);
    if (a.extent <= b.extent) {
        if (prefix(a.key, b.extent) != b.key) return join(a.key, own(a), b.key, own(b));
        if (b.block) return own(b);
        if (a.extent < b.extent) {
            const bool right = side(a.key, b.extent);
            const View old = half(b, right);
            const Id made = merge(a, old);
            if (made == old.id) {
                drop(made);
                return own(b);
            }
            const Id other = own(half(b, !right));
            return right ? branch(b.key, b.extent, other, made) : branch(b.key, b.extent, made, other);
        }
        const Id l = merge(half(a, false), half(b, false)), r = merge(half(a, true), half(b, true));
        const bool like_b = l == b.left && r == b.right, like_a = !a.block && l == a.left && r == a.right;
        if (like_a || like_b) {
            drop(l);
            drop(r);
            return own(like_b ? b : a);
        }
        return branch(b.key, b.extent, l, r);
    }
    if (prefix(b.key, a.extent) != a.key) return join(a.key, own(a), b.key, own(b));
    if (a.block && b.block && a.content == b.content) return own(a);
    const bool right = side(b.key, a.extent);
    const View old = half(a, right);
    const Id made = merge(old, b);
    if (made == old.id) {
        drop(made);
        return own(a);
    }
    const Id other = own(half(a, !right));
    return right ? branch(a.key, a.extent, other, made) : branch(a.key, a.extent, made, other);
}

/// The shape of a trie depends only on its contents, so equal maps match node by
/// node.
bool PMap::same(Id a, Id b) {
    if (a == b) return true;
    if (!a || !b) return false;
    const Node &x = nodes[a], &y = nodes[b];
    if (x.shape != y.shape || x.key != y.key) return false;
    if (x.block()) return x.content() == y.content();
    return same(x.a, y.a) && same(x.b, y.b);
}

PMap::Maybe PMap::get(uint32_t key) const {
    if (!root) return std::nullopt;
    const Node* n = &nodes[root];
    while (!n->block()) n = &nodes[side(key, n->extent()) ? n->b : n->a];
    if (prefix(key, n->extent()) != n->key) return std::nullopt;
    return n->content();
}

void PMap::put(uint32_t key, int size, Content c) {
    const Id made = root ? put(view(root), key, size, c) : block(key, size, c);
    drop(std::exchange(root, made));
}

void PMap::erase(uint32_t key, int size) {
    if (!root) return;
    const Id made = erase(view(root), key, size);
    drop(std::exchange(root, made));
}

void PMap::overlay(const PMap& other) {
    if (!other.root || root == other.root) return;
    if (!root) {
        hold(root = other.root);
        return;
    }
    const Id made = merge(view(root), view(other.root));
    drop(std::exchange(root, made));
}

}  // namespace gblanes
