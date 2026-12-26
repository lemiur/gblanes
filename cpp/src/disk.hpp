// Growing arrays whose contents live in a temporary file.
//
// Large games need more snapshots and trees than fit in memory. These arrays are
// mapped from a scratch file: the operating system keeps the parts in use in
// memory, writes the rest to disk when memory gets short, and reads it back when
// it is needed. An array starts out in ordinary memory, so small programs never
// create a file.
//
// Elements never move while an array grows, so pointers to them stay valid.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace gblanes {

/// Settings for all scratch files of the program.
struct Scratch {
    /// Where to put them; empty means the system's folder for temporary files.
    static void use_directory(const std::string& utf8);
    /// Stop using more than this much memory for mapped files at a time; 0 means
    /// that the system decides.
    static void limit_memory(uint64_t bytes);
    /// Bytes in scratch files now.
    static uint64_t in_use();
    /// Whether the drive is nearly full. The analysis stops then, while there is
    /// still room to finish what it is doing.
    static bool nearly_full();
};

/// A growing block of bytes at a fixed address. New bytes are zero.
class DiskMemory {
public:
    DiskMemory() = default;
    DiskMemory(DiskMemory&& o) noexcept { swap(o); }
    DiskMemory& operator=(DiskMemory&& o) noexcept {
        DiskMemory gone(std::move(*this));
        swap(o);
        return *this;
    }
    ~DiskMemory() { release(); }

    std::byte* data() const { return base; }
    size_t size() const { return mapped; }
    /// Make at least `bytes` available. Throws `Error` if the drive is full.
    void grow(size_t bytes);

private:
    struct Chunk {
        size_t size;
        bool in_file;
    };
    std::byte* base = nullptr;
    size_t mapped = 0, file_size = 0;
    std::vector<Chunk> chunks;
    /// Handle or descriptor of the file, if there is one.
    intptr_t file = -1;

    void swap(DiskMemory& o) noexcept {
        std::swap(base, o.base);
        std::swap(mapped, o.mapped);
        std::swap(file_size, o.file_size);
        std::swap(chunks, o.chunks);
        std::swap(file, o.file);
    }
    void reserve();
    void open_file();
    void map(size_t size, bool in_file);
    void release() noexcept;
};

template <class T>
class DiskArray {
    static_assert(std::is_trivially_copyable_v<T>);
    DiskMemory memory;
    size_t n = 0;

public:
    size_t size() const { return n; }
    bool empty() const { return n == 0; }
    T* data() const { return reinterpret_cast<T*>(memory.data()); }
    T& operator[](size_t i) { return data()[i]; }
    const T& operator[](size_t i) const { return data()[i]; }

    void push_back(const T& x) {
        const T copy = x;
        if ((n + 1) * sizeof(T) > memory.size()) memory.grow((n + 1) * sizeof(T));
        data()[n++] = copy;
    }
    /// New elements are zero.
    void resize(size_t count) {
        if (count * sizeof(T) > memory.size()) memory.grow(count * sizeof(T));
        // Beyond `n` there may be remains of elements that were dropped.
        if (count > n) std::memset(static_cast<void*>(data() + n), 0, (count - n) * sizeof(T));
        n = count;
    }
    /// Drop the elements from `count` on.
    void truncate(size_t count) { n = count; }
};

}  // namespace gblanes
