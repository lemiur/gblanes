#include "disk.hpp"

#include "rom.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <winioctl.h>
#else
#include <cerrno>
#include <cstdlib>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace gblanes {

namespace fs = std::filesystem;

namespace {

/// Address space set aside for each array. Costs nothing until it is used.
constexpr size_t RESERVED = size_t{1} << 40;
/// Views have to start at multiples of this on Windows.
constexpr size_t UNIT = size_t{64} << 10;
/// An array uses ordinary memory up to here, and a file beyond.
constexpr size_t IN_MEMORY = size_t{8} << 20;
constexpr size_t MAX_CHUNK = size_t{256} << 20;
/// Leave this much of the drive alone.
constexpr uint64_t KEEP_FREE = uint64_t{5} << 30;

std::atomic<uint64_t> bytes_in_files{0};

fs::path& directory() {
    static fs::path p;
    return p;
}

fs::path folder() { return directory().empty() ? fs::temp_directory_path() : directory(); }

uint64_t room() {
    std::error_code failed;
    const fs::space_info s = fs::space(folder(), failed);
    return failed ? UINT64_MAX : s.available;
}

[[noreturn]] void fail(const char* what) {
#ifdef _WIN32
    const std::error_code e(static_cast<int>(GetLastError()), std::system_category());
#else
    const std::error_code e(errno, std::generic_category());
#endif
    const std::u8string where = folder().u8string();
    throw Error{std::format("cannot {} in {}: {}", what, std::string(where.begin(), where.end()), e.message())};
}

#ifdef _WIN32
/// Mapping a file into the middle of reserved address space needs functions that
/// only exist since Windows 10 1803, and that are missing from kernel32.lib.
struct Functions {
    using Alloc = PVOID(WINAPI*)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, void*, ULONG);
    using Map = PVOID(WINAPI*)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG, void*, ULONG);
    Alloc alloc = nullptr;
    Map map = nullptr;
    Functions() {
        if (const HMODULE m = GetModuleHandleW(L"kernelbase.dll")) {
            alloc = reinterpret_cast<Alloc>(reinterpret_cast<void*>(GetProcAddress(m, "VirtualAlloc2")));
            map = reinterpret_cast<Map>(reinterpret_cast<void*>(GetProcAddress(m, "MapViewOfFile3")));
        }
        if (!alloc || !map) throw Error{"this needs Windows 10 version 1803 or newer"};
    }
};

const Functions& api() {
    static const Functions f;
    return f;
}
#endif

}  // namespace

void Scratch::use_directory(const std::string& utf8) {
    const fs::path p(std::u8string(utf8.begin(), utf8.end()));
    std::error_code failed;
    if (!fs::is_directory(p, failed)) throw Error{"the scratch folder does not exist: " + utf8};
    directory() = p;
}

uint64_t Scratch::in_use() { return bytes_in_files; }

bool Scratch::nearly_full() { return in_use() > 0 && room() < KEEP_FREE; }

void Scratch::limit_memory(uint64_t bytes) {
#ifdef _WIN32
    // Pages beyond the limit are written to the file by the system, which still
    // keeps them in memory that nobody else needs.
    if (bytes == 0) return;
    const SIZE_T low = SIZE_T{16} << 20, high = std::max<SIZE_T>(static_cast<SIZE_T>(bytes), low * 4);
    SetProcessWorkingSetSizeEx(GetCurrentProcess(), low, high,
                               QUOTA_LIMITS_HARDWS_MIN_DISABLE | QUOTA_LIMITS_HARDWS_MAX_ENABLE);
#else
    static_cast<void>(bytes);
#endif
}

void DiskMemory::grow(size_t bytes) {
    if (!base) reserve();
    while (mapped < bytes) {
        // Double in size, within reason.
        size_t size = std::clamp(mapped, UNIT, MAX_CHUNK);
        size = std::max(size, std::min(bytes - mapped, MAX_CHUNK));
        size = (size + UNIT - 1) / UNIT * UNIT;
        if (mapped + size >= RESERVED) throw Error{"the analysis has outgrown its address space"};
        const bool in_file = mapped + size > IN_MEMORY;
        if (in_file && file == -1) open_file();
        map(size, in_file);
        chunks.push_back({size, in_file});
        mapped += size;
        if (in_file) {
            file_size += size;
            bytes_in_files += size;
        }
    }
}

#ifdef _WIN32

void DiskMemory::reserve() {
    base = static_cast<std::byte*>(api().alloc(GetCurrentProcess(), nullptr, RESERVED,
                                               MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0));
    if (!base) fail("reserve address space");
}

void DiskMemory::open_file() {
    static std::atomic<uint32_t> count{0};
    const fs::path p = folder() / std::format("gblanes-{}-{}.tmp", GetCurrentProcessId(), count++);
    // "Temporary" asks the system not to write anything while memory suffices;
    // "delete on close" removes the file even if the program is killed.
    const HANDLE h = CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_RANDOM_ACCESS,
                                 nullptr);
    if (h == INVALID_HANDLE_VALUE) fail("create a scratch file");
    file = reinterpret_cast<intptr_t>(h);
}

void DiskMemory::map(size_t size, bool in_file) {
    std::byte* at = base + mapped;
    // Cut the piece to be replaced out of the reserved space.
    if (!VirtualFree(at, size, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) fail("split address space");
    if (!in_file) {
        if (!api().alloc(GetCurrentProcess(), at, size, MEM_RESERVE | MEM_COMMIT | MEM_REPLACE_PLACEHOLDER,
                         PAGE_READWRITE, nullptr, 0)) {
            throw std::bad_alloc();
        }
        return;
    }
    const uint64_t end = file_size + size;
    const HANDLE m = CreateFileMappingW(reinterpret_cast<HANDLE>(file), nullptr, PAGE_READWRITE,
                                        static_cast<DWORD>(end >> 32), static_cast<DWORD>(end), nullptr);
    if (!m) fail("extend a scratch file");
    const void* view = api().map(m, GetCurrentProcess(), at, file_size, size, MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE,
                                 nullptr, 0);
    const DWORD error = GetLastError();
    CloseHandle(m);  // the view keeps it alive
    SetLastError(error);
    if (!view) fail("map a scratch file");
}

void DiskMemory::release() noexcept {
    if (!base) return;
    std::byte* at = base;
    for (const Chunk& c : chunks) {
        if (c.in_file) {
            UnmapViewOfFile(at);
        } else {
            VirtualFree(at, 0, MEM_RELEASE);
        }
        at += c.size;
    }
    VirtualFree(at, 0, MEM_RELEASE);
    if (file != -1) CloseHandle(reinterpret_cast<HANDLE>(file));
    bytes_in_files -= file_size;
    base = nullptr;
    mapped = file_size = 0;
    chunks.clear();
    file = -1;
}

#else

void DiskMemory::reserve() {
    void* p = mmap(nullptr, RESERVED, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) fail("reserve address space");
    base = static_cast<std::byte*>(p);
}

void DiskMemory::open_file() {
    std::string name = (folder() / "gblanes-XXXXXX").string();
    const int fd = mkstemp(name.data());
    if (fd < 0) fail("create a scratch file");
    unlink(name.c_str());  // gone as soon as it is closed
    file = fd;
}

void DiskMemory::map(size_t size, bool in_file) {
    std::byte* at = base + mapped;
    void* p;
    if (in_file) {
        const int fd = static_cast<int>(file);
        if (ftruncate(fd, static_cast<off_t>(file_size + size)) != 0) fail("extend a scratch file");
        p = mmap(at, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, static_cast<off_t>(file_size));
    } else {
        p = mmap(at, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    }
    if (p == MAP_FAILED) fail("map a scratch file");
}

void DiskMemory::release() noexcept {
    if (!base) return;
    munmap(base, RESERVED);
    if (file != -1) close(static_cast<int>(file));
    bytes_in_files -= file_size;
    base = nullptr;
    mapped = file_size = 0;
    chunks.clear();
    file = -1;
}

#endif

}  // namespace gblanes
