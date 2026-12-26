// Hash map and set for small keys, with a fixed iteration order.
//
// The order in which some tables are walked decides which expression gets which
// number, and through that the order of alternatives in the output. So the order
// must not depend on the compiler or its standard library. This is the layout of
// Rust's `HashMap` ("SwissTable": 16 control bytes probed at once, triangular
// probing, 7/8 load) combined with FxHash, step for step, from the time when both
// versions wrote the same files. They do not any more, but with another order the
// listings would change.

#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define GBLANES_SSE2 1
#endif

namespace gblanes {

/// FxHash; fast, and good enough for the numbers hashed here.
struct Fx {
    uint64_t h = 0;
    void add(uint64_t v) { h = (std::rotl(h, 5) ^ v) * 0x517c'c1b7'2722'0a95ull; }
    uint64_t finish() const { return h ^ (h >> 29); }
};

template <class T>
    requires std::is_integral_v<T> || std::is_enum_v<T>
void hash_into(Fx& fx, T v) { fx.add(static_cast<uint64_t>(v)); }

template <class A, class B>
void hash_into(Fx& fx, const std::pair<A, B>& p) {
    hash_into(fx, p.first);
    hash_into(fx, p.second);
}

template <class T, size_t N>
void hash_into(Fx& fx, const std::array<T, N>& a) {
    for (const T& x : a) hash_into(fx, x);
}

namespace detail {

constexpr size_t GROUP = 16;
constexpr uint8_t EMPTY = 0xFF;
constexpr uint8_t DELETED = 0x80;

/// Sixteen control bytes. Results have one bit per byte, lowest first.
struct Group {
#ifdef GBLANES_SSE2
    __m128i v;
    explicit Group(const uint8_t* p) : v(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p))) {}
    uint32_t match(uint8_t b) const {
        return static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(v, _mm_set1_epi8(static_cast<char>(b)))));
    }
    /// Empty or deleted: the top bit is set.
    uint32_t vacant() const { return static_cast<uint32_t>(_mm_movemask_epi8(v)); }
#else
    std::array<uint8_t, GROUP> v;
    explicit Group(const uint8_t* p) { std::memcpy(v.data(), p, GROUP); }
    uint32_t match(uint8_t b) const {
        uint32_t m = 0;
        for (size_t i = 0; i < GROUP; i++) m |= static_cast<uint32_t>(v[i] == b) << i;
        return m;
    }
    uint32_t vacant() const {
        uint32_t m = 0;
        for (size_t i = 0; i < GROUP; i++) m |= static_cast<uint32_t>(v[i] >> 7) << i;
        return m;
    }
#endif
    uint32_t empty() const { return match(EMPTY); }
    uint32_t full() const { return ~vacant() & 0xFFFF; }
};

/// The table under both containers. `Slot` holds the key, and the value if there
/// is one; `KeyOf` gets the key out of it.
template <class Slot, class Key, class KeyOf>
class Table {
public:
    Table() = default;
    Table(const Table& o) { copy_from(o); }
    Table(Table&& o) noexcept { swap(o); }
    Table& operator=(const Table& o) {
        if (this != &o) {
            Table t(o);
            swap(t);
        }
        return *this;
    }
    Table& operator=(Table&& o) noexcept {
        if (this != &o) {
            Table t(std::move(o));
            swap(t);
        }
        return *this;
    }
    ~Table() { release(); }

    void swap(Table& o) noexcept {
        std::swap(ctrl_, o.ctrl_);
        std::swap(slots_, o.slots_);
        std::swap(mask_, o.mask_);
        std::swap(items_, o.items_);
        std::swap(growth_left_, o.growth_left_);
    }

    size_t size() const { return items_; }
    bool empty() const { return items_ == 0; }

    static uint64_t hash(const Key& k) {
        Fx fx;
        hash_into(fx, k);
        return fx.finish();
    }

    Slot* find(uint64_t h, const Key& k) const {
        if (!ctrl_) return nullptr;
        size_t pos = h & mask_, stride = 0;
        const uint8_t tag = static_cast<uint8_t>(h >> 57);
        while (true) {
            Group g(ctrl_ + pos);
            for (uint32_t m = g.match(tag); m; m &= m - 1) {
                Slot* s = slots_ + ((pos + static_cast<size_t>(std::countr_zero(m))) & mask_);
                if (KeyOf{}(*s) == k) return s;
            }
            if (g.empty()) return nullptr;
            stride += GROUP;
            pos = (pos + stride) & mask_;
        }
    }

    void reserve(size_t additional) {
        if (additional <= growth_left_) return;
        const size_t need = items_ + additional, full = ctrl_ ? capacity(mask_) : 0;
        // Mostly tombstones: the same size will do once they are gone.
        rebuild(need <= full / 2 ? mask_ + 1 : buckets_for(need > full + 1 ? need : full + 1));
    }

    /// Add a key that is not there yet, after `reserve(1)`.
    template <class... Args>
    Slot* add(uint64_t h, Args&&... args) {
        const size_t i = vacant_for(h);
        growth_left_ -= ctrl_[i] & 1;  // a tombstone was already counted
        set_ctrl(i, static_cast<uint8_t>(h >> 57));
        items_++;
        return ::new (static_cast<void*>(slots_ + i)) Slot(std::forward<Args>(args)...);
    }

    bool erase(const Key& k) {
        Slot* s = find(hash(k), k);
        if (!s) return false;
        const size_t i = static_cast<size_t>(s - slots_);
        const uint32_t before = Group(ctrl_ + ((i - GROUP) & mask_)).empty();
        const uint32_t after = Group(ctrl_ + i).empty();
        // Only if no probe can have passed over this slot may it become empty.
        const int run = std::countl_zero(static_cast<uint16_t>(before)) + std::countr_zero(static_cast<uint16_t>(after));
        if (run >= static_cast<int>(GROUP)) {
            set_ctrl(i, DELETED);
        } else {
            set_ctrl(i, EMPTY);
            growth_left_++;
        }
        items_--;
        s->~Slot();
        return true;
    }

    /// Remove everything but keep the memory.
    void clear() {
        if (!ctrl_) return;
        destroy_all();
        std::memset(ctrl_, EMPTY, mask_ + 1 + GROUP);
        items_ = 0;
        growth_left_ = capacity(mask_);
    }

    template <class S>
    class Iter {
    public:
        Iter(const uint8_t* c, S* s, size_t i, size_t end) : ctrl(c), slots(s), at(i), end(end) { skip(); }
        S& operator*() const { return slots[at]; }
        S* operator->() const { return slots + at; }
        Iter& operator++() {
            at++;
            skip();
            return *this;
        }
        bool operator==(const Iter& o) const { return at == o.at; }

    private:
        void skip() {
            while (at < end && ctrl[at] & 0x80) at++;
        }
        const uint8_t* ctrl;
        S* slots;
        size_t at, end;
    };

    size_t buckets() const { return ctrl_ ? mask_ + 1 : 0; }
    Iter<Slot> begin() { return {ctrl_, slots_, 0, buckets()}; }
    Iter<Slot> end() { return {ctrl_, slots_, buckets(), buckets()}; }
    Iter<const Slot> begin() const { return {ctrl_, slots_, 0, buckets()}; }
    Iter<const Slot> end() const { return {ctrl_, slots_, buckets(), buckets()}; }

private:
    static size_t capacity(size_t mask) { return mask < 8 ? mask : (mask + 1) / 8 * 7; }

    static size_t buckets_for(size_t cap) {
        if (cap < 4) return 4;
        if (cap < 8) return 8;
        return std::bit_ceil(cap * 8 / 7);
    }

    void allocate(size_t buckets) {
        slots_ = std::allocator<Slot>().allocate(buckets);
        ctrl_ = new uint8_t[buckets + GROUP];
        mask_ = buckets - 1;
    }

    void destroy_all() {
        if constexpr (!std::is_trivially_destructible_v<Slot>) {
            for (size_t i = 0; i <= mask_; i++) {
                if (!(ctrl_[i] & 0x80)) slots_[i].~Slot();
            }
        }
    }

    void release() {
        if (!ctrl_) return;
        destroy_all();
        std::allocator<Slot>().deallocate(slots_, mask_ + 1);
        delete[] ctrl_;
    }

    void copy_from(const Table& o) {
        if (!o.ctrl_) return;
        allocate(o.mask_ + 1);
        std::memcpy(ctrl_, o.ctrl_, mask_ + 1 + GROUP);
        for (size_t i = 0; i <= mask_; i++) {
            if (!(ctrl_[i] & 0x80)) ::new (static_cast<void*>(slots_ + i)) Slot(o.slots_[i]);
        }
        items_ = o.items_;
        growth_left_ = o.growth_left_;
    }

    void rebuild(size_t buckets) {
        Table t;
        t.allocate(buckets);
        std::memset(t.ctrl_, EMPTY, buckets + GROUP);
        t.growth_left_ = capacity(buckets - 1);
        for (Slot& s : *this) t.add(hash(KeyOf{}(s)), std::move(s));
        swap(t);
    }

    size_t vacant_for(uint64_t h) const {
        size_t pos = h & mask_, stride = 0;
        while (true) {
            if (const uint32_t m = Group(ctrl_ + pos).vacant()) {
                const size_t i = (pos + static_cast<size_t>(std::countr_zero(m))) & mask_;
                // In a table smaller than a group, the bytes past the end can
                // point back at a slot that is taken.
                if (ctrl_[i] & 0x80) return i;
                return static_cast<size_t>(std::countr_zero(Group(ctrl_).vacant()));
            }
            stride += GROUP;
            pos = (pos + stride) & mask_;
        }
    }

    /// The first bytes are repeated at the end, so that a group can be read from
    /// any position.
    void set_ctrl(size_t i, uint8_t c) {
        ctrl_[i] = c;
        ctrl_[((i - GROUP) & mask_) + GROUP] = c;
    }

    uint8_t* ctrl_ = nullptr;
    Slot* slots_ = nullptr;
    size_t mask_ = 0, items_ = 0, growth_left_ = 0;
};

struct First {
    template <class P>
    const auto& operator()(const P& p) const { return p.first; }
};

struct Self {
    template <class T>
    const T& operator()(const T& x) const { return x; }
};

}  // namespace detail

template <class K, class V>
class FxMap {
    using Table = detail::Table<std::pair<K, V>, K, detail::First>;
    Table t;

public:
    size_t size() const { return t.size(); }
    bool empty() const { return t.empty(); }
    void clear() { t.clear(); }

    V* get(const K& k) {
        auto* s = t.find(Table::hash(k), k);
        return s ? &s->second : nullptr;
    }
    const V* get(const K& k) const {
        auto* s = t.find(Table::hash(k), k);
        return s ? &s->second : nullptr;
    }
    bool contains(const K& k) const { return get(k) != nullptr; }

    /// Set a value, replacing the old one if there is one.
    void insert(const K& k, V v) {
        const uint64_t h = Table::hash(k);
        t.reserve(1);
        if (auto* s = t.find(h, k)) {
            s->second = std::move(v);
        } else {
            t.add(h, k, std::move(v));
        }
    }

    /// The value of a key, which is created by `make` if it is not there.
    template <class F>
    V& get_or(const K& k, F&& make) {
        const uint64_t h = Table::hash(k);
        if (auto* s = t.find(h, k)) return s->second;
        V v = make();
        t.reserve(1);
        return t.add(h, k, std::move(v))->second;
    }
    V& operator[](const K& k) {
        return get_or(k, [] { return V(); });
    }

    bool erase(const K& k) { return t.erase(k); }

    /// Take a value out of the map; a default one if it is not there.
    V take(const K& k) {
        V out{};
        if (V* v = get(k)) {
            out = std::move(*v);
            erase(k);
        }
        return out;
    }

    /// Later pairs win. Room is made for all of them up front.
    static FxMap collect(const std::vector<std::pair<K, V>>& items) {
        FxMap m;
        m.t.reserve(items.size());
        for (const auto& [k, v] : items) m.insert(k, v);
        return m;
    }

    auto begin() { return t.begin(); }
    auto end() { return t.end(); }
    auto begin() const { return t.begin(); }
    auto end() const { return t.end(); }
};

template <class K>
class FxSet {
    using Table = detail::Table<K, K, detail::Self>;
    Table t;

public:
    size_t size() const { return t.size(); }
    bool empty() const { return t.empty(); }
    void clear() { t.clear(); }
    bool contains(const K& k) const { return t.find(Table::hash(k), k) != nullptr; }

    /// Returns whether the key is new.
    bool insert(const K& k) {
        const uint64_t h = Table::hash(k);
        t.reserve(1);
        if (t.find(h, k)) return false;
        t.add(h, k);
        return true;
    }
    template <class Range>
    void insert_all(const Range& r) {
        for (const auto& k : r) insert(k);
    }
    bool erase(const K& k) { return t.erase(k); }

    auto begin() const { return t.begin(); }
    auto end() const { return t.end(); }
};

}  // namespace gblanes
