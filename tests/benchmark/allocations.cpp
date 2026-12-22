#include "allocations.h"

#include <atomic>
#include <cstddef>

/* The sanitizers replace the same functions */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define HAS_SANITIZER 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define HAS_SANITIZER 1
#endif
#endif

#if defined(HAS_SANITIZER)
/* not counted */
#elif defined(_WIN32)
#include <windows.h>

#include <psapi.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#define COUNT_ALLOCATIONS 1
#elif defined(__GLIBC__)
#include <pthread.h>
#define COUNT_ALLOCATIONS 1
#endif

#ifdef COUNT_ALLOCATIONS

namespace {

/** Doesn't allocate anything, which std::this_thread::get_id() may do */
auto current_thread() {
#ifdef _WIN32
    return GetCurrentThreadId();
#else
    return pthread_self();
#endif
}

std::atomic<bool> counting;
std::atomic<decltype(current_thread())> counted_thread;
std::atomic<int64_t> calls, bytes;

void add(std::size_t size) {
    if (!counting || counted_thread != current_thread()) return;
    calls.fetch_add(1, std::memory_order_relaxed);
    bytes.fetch_add(static_cast<int64_t>(size), std::memory_order_relaxed);
}

}  // namespace

#ifdef _WIN32

/* A library on Windows always calls the function that it was linked to. That is an address in its table of imports,
 * which can be replaced. */

namespace {

struct Runtime {
    decltype(&malloc) malloc = nullptr;
    decltype(&calloc) calloc = nullptr;
    decltype(&realloc) realloc = nullptr;
};
Runtime runtime;

void *counting_malloc(std::size_t size) {
    add(size);
    return runtime.malloc(size);
}

void *counting_calloc(std::size_t count, std::size_t size) {
    add(count * size);
    return runtime.calloc(count, size);
}

void *counting_realloc(void *memory, std::size_t size) {
    add(size);
    return runtime.realloc(memory, size);
}

struct Replacement {
    const char *name;
    void *function;
};

/** Others, like msvcrt.dll or the one for debugging, have to free their memory themselves */
bool is_runtime(const char *library) {
    return _stricmp(library, "ucrtbase.dll") == 0 || _strnicmp(library, "api-ms-win-crt-heap-", 20) == 0;
}

/** @return How many functions were replaced */
int replace_imports(HMODULE module, std::span<const Replacement> replacements) {
    auto *const base = reinterpret_cast<std::byte *>(module);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY &directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress) return 0;

    int ret = 0;
    const auto *library = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + directory.VirtualAddress);
    for (; library->Name; library++) {
        if (!library->OriginalFirstThunk || !is_runtime(reinterpret_cast<const char *>(base + library->Name))) continue;
        const std::byte *import = base + library->OriginalFirstThunk;
        std::byte *place = base + library->FirstThunk;
        for (;; import += sizeof(IMAGE_THUNK_DATA), place += sizeof(IMAGE_THUNK_DATA)) {
            /* some libraries don't align these structures */
            IMAGE_THUNK_DATA entry;
            std::memcpy(&entry, import, sizeof(entry));
            if (!entry.u1.AddressOfData) break;
            if (entry.u1.Ordinal & IMAGE_ORDINAL_FLAG) continue;
            const auto *name =
                reinterpret_cast<const char *>(base + entry.u1.AddressOfData + offsetof(IMAGE_IMPORT_BY_NAME, Name));
            for (const Replacement &replacement : replacements) {
                if (std::strcmp(name, replacement.name) != 0) continue;
                DWORD protection = 0;
                if (!VirtualProtect(place, sizeof(void *), PAGE_READWRITE, &protection)) continue;
                std::memcpy(place, &replacement.function, sizeof(void *));
                VirtualProtect(place, sizeof(void *), protection, &protection);
                ret++;
            }
        }
    }
    return ret;
}

/** Libraries that are loaded later don't count, so that this has to be called again */
bool install() {
    if (!runtime.malloc) {
        const HMODULE library = GetModuleHandleW(L"ucrtbase.dll");
        if (!library) return false;
        const auto find = [&](const char *name) { return reinterpret_cast<void *>(GetProcAddress(library, name)); };
        runtime.malloc = reinterpret_cast<decltype(runtime.malloc)>(find("malloc"));
        runtime.calloc = reinterpret_cast<decltype(runtime.calloc)>(find("calloc"));
        runtime.realloc = reinterpret_cast<decltype(runtime.realloc)>(find("realloc"));
    }
    if (!runtime.malloc || !runtime.calloc || !runtime.realloc) return false;

    const std::array replacements{
        Replacement{"malloc", reinterpret_cast<void *>(&counting_malloc)},
        Replacement{"calloc", reinterpret_cast<void *>(&counting_calloc)},
        Replacement{"realloc", reinterpret_cast<void *>(&counting_realloc)},
    };
    std::array<HMODULE, 1024> modules{};
    DWORD size = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules.data(), sizeof(modules), &size)) return false;
    int replaced = 0;
    for (std::size_t i = 0; i < std::min<std::size_t>(size / sizeof(HMODULE), modules.size()); i++)
        replaced += replace_imports(modules[i], replacements);
    return replaced > 0;
}

}  // namespace

#else

/* The functions of a program are used instead of the ones of the libraries on Linux */

extern "C" {
    void *__libc_malloc(std::size_t size);
    void *__libc_calloc(std::size_t count, std::size_t size);
    void *__libc_realloc(void *memory, std::size_t size);

    void *malloc(std::size_t size) noexcept {
        add(size);
        return __libc_malloc(size);
    }

    void *calloc(std::size_t count, std::size_t size) noexcept {
        add(count * size);
        return __libc_calloc(count, size);
    }

    void *realloc(void *memory, std::size_t size) noexcept {
        add(size);
        return __libc_realloc(memory, size);
    }
}

static bool install() { return true; }

#endif

bool Allocations::start() {
    if (!install()) return false;
    calls = 0;
    bytes = 0;
    counted_thread = current_thread();
    counting = true;
    return true;
}

Allocations::Count Allocations::stop() {
    counting = false;
    return {.calls = calls, .bytes = bytes};
}

#else

bool Allocations::start() { return false; }
Allocations::Count Allocations::stop() { return {}; }

#endif
