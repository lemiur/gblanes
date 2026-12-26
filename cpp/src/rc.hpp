// Shared ownership without atomic counting; the analyzer runs on one thread.

#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

namespace gblanes {

template <class T>
class Rc {
    struct Box {
        T value;
        uint32_t refs;
    };
    Box* p = nullptr;

public:
    Rc() = default;
    Rc(const Rc& o) : p(o.p) {
        if (p) p->refs++;
    }
    Rc(Rc&& o) noexcept : p(std::exchange(o.p, nullptr)) {}
    Rc& operator=(Rc o) noexcept {
        std::swap(p, o.p);
        return *this;
    }
    ~Rc() {
        if (p && --p->refs == 0) delete p;
    }

    static Rc make(T value) {
        Rc r;
        r.p = new Box{std::move(value), 1};
        return r;
    }

    explicit operator bool() const { return p != nullptr; }
    const T& operator*() const { return p->value; }
    const T* operator->() const { return &p->value; }
    bool same(const Rc& o) const { return p == o.p; }
};

}  // namespace gblanes
