#include "core/mapped_file.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include <QFile>

#include "core/crash_handler.h"
#include "core/logging.h"
#include "core/translations.h"

#ifdef Q_OS_WIN
#include <windows.h>
/* these are missing if the headers are set to an older system than the one that Qt needs */
#ifndef MEM_RESERVE_PLACEHOLDER
#define MEM_RESERVE_PLACEHOLDER 0x00040000
#define MEM_REPLACE_PLACEHOLDER 0x00004000
#endif
#ifndef MEM_PRESERVE_PLACEHOLDER
#define MEM_PRESERVE_PLACEHOLDER 0x00000002
#endif
#else
#include <cerrno>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

/**
 * What the handler of a failure knows about a file. It can run in any thread at any time, also while that thread has
 * a lock or gets memory. So it only uses this array, and calls nothing but the system.
 */
struct Range {
    std::atomic<std::uintptr_t> begin = 0; /**< 0 if it isn't used */
    std::atomic<std::size_t> size = 0;
    std::atomic<bool> has_failed = false;
#ifdef Q_OS_WIN
    std::atomic_flag is_locked;
    std::atomic<bool> is_empty = false; /**< The file isn't there any more, only its addresses */
#endif
};
std::array<Range, 256> ranges;

/* a crash inside of the handler would be the end */
static_assert(std::atomic<std::uintptr_t>::is_always_lock_free && std::atomic<bool>::is_always_lock_free);

std::mutex files_mutex;
std::vector<MappedFile *> files; /**< In the order in which they were opened */

#ifdef Q_OS_WIN

/* The parameters at the end are only for things that aren't needed here. MinGW has no library with these functions, but
 * all systems that Qt 6 supports have them. */
using Allocate = void *(WINAPI *)(HANDLE, void *, SIZE_T, ULONG, ULONG, void *, ULONG);
using MapView = void *(WINAPI *)(HANDLE, HANDLE, void *, ULONG64, SIZE_T, ULONG, ULONG, void *, ULONG);
using UnmapView = BOOL(WINAPI *)(HANDLE, void *, ULONG);

struct Functions {
    Allocate allocate = find<Allocate>("VirtualAlloc2");
    MapView map = find<MapView>("MapViewOfFile3");
    UnmapView unmap = find<UnmapView>("UnmapViewOfFile2");
    bool areThere() const { return allocate && map && unmap; }

   private:
    template <class Function>
    static Function find(const char *name) {
        const HMODULE library = GetModuleHandleW(L"kernelbase.dll");
        return library ? reinterpret_cast<Function>(reinterpret_cast<void *>(GetProcAddress(library, name))) : nullptr;
    }
};
Functions functions; /**< The handler must not look for them */

/**
 * Take the file away, but keep its addresses, so that nobody else can get them. One page of a file can't be replaced.
 * Other threads can read the file at the same time. They get a failure, too, and wait for the lock.
 */
bool make_empty(Range &range) {
    if (range.is_empty) return true;
    auto *begin = reinterpret_cast<void *>(range.begin.load());
    if (!functions.unmap(GetCurrentProcess(), begin, MEM_PRESERVE_PLACEHOLDER)) return false;
    /* the memory itself is only taken when somebody looks at it, a file can have gigabytes */
    if (!functions.allocate(
            GetCurrentProcess(), begin, range.size, MEM_RESERVE | MEM_REPLACE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0))
        return false;
    range.is_empty = true;
    return true;
}

bool replace_part(Range &range, std::uintptr_t address) {
    while (range.is_locked.test_and_set(std::memory_order_acquire)) SwitchToThread();
    const bool is_done = make_empty(range);
    range.is_locked.clear(std::memory_order_release);
    if (!is_done) return false;
    constexpr std::size_t part = 64 * 1024;
    const std::size_t offset = (address - range.begin) / part * part;
    return VirtualAlloc(
        reinterpret_cast<void *>(range.begin + offset), std::min(part, range.size - offset), MEM_COMMIT, PAGE_READONLY);
}

std::size_t page_size() {
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return info.dwPageSize;
}

/** @return The address, 0 if there was an error */
std::uintptr_t map_file(const QString &path, std::size_t &size, QString &error) {
    const auto fail = [&error] {
        error = qt_error_string(static_cast<int>(GetLastError()));
        return std::uintptr_t{0};
    };
    if (!functions.areThere()) {
        error = QStringLiteral("Windows is too old");
        return 0;
    }
    const auto name = path.toStdWString();
    const HANDLE file = CreateFileW(
        name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) return fail();
    LARGE_INTEGER length{};
    const HANDLE content =
        GetFileSizeEx(file, &length) ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
    if (!content) {
        fail();
        CloseHandle(file);
        return 0;
    }
    size = static_cast<std::size_t>(length.QuadPart);
    const std::size_t pages = (size + page_size() - 1) / page_size() * page_size();
    const HANDLE process = GetCurrentProcess();
    void *begin =
        functions.allocate(process, nullptr, pages, MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0);
    void *view =
        begin ? functions.map(content, process, begin, 0, size, MEM_REPLACE_PLACEHOLDER, PAGE_READONLY, nullptr, 0)
              : nullptr;
    if (!view) {
        fail();
        if (begin) VirtualFree(begin, 0, MEM_RELEASE);
    }
    /* the view keeps both of them open */
    CloseHandle(content);
    CloseHandle(file);
    return reinterpret_cast<std::uintptr_t>(view);
}

void unmap_file(Range &range, void *begin) {
    if (range.is_empty)
        VirtualFree(begin, 0, MEM_RELEASE);
    else
        UnmapViewOfFile(begin);
    range.is_empty = false;
}

#else

/* the handler can't ask for it */
std::atomic<std::size_t> the_page_size = 4096;
std::size_t page_size() { return the_page_size; }

/** Put a page with zeros over the one of the file. Other threads can do the same at the same time. */
bool replace_part(Range &, std::uintptr_t address) {
    const int last_error = errno;
    const std::size_t size = the_page_size;
    void *page = mmap(
        reinterpret_cast<void *>(address / size * size), size, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1,
        0);
    errno = last_error;
    return page != MAP_FAILED;
}

/** @return The address, 0 if there was an error */
std::uintptr_t map_file(const QString &path, std::size_t &size, QString &error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return 0;
    }
    size = static_cast<std::size_t>(file.size());
    void *begin = size ? mmap(nullptr, size, PROT_READ, MAP_SHARED, file.handle(), 0) : MAP_FAILED;
    if (begin != MAP_FAILED) return reinterpret_cast<std::uintptr_t>(begin);
    error = size ? qt_error_string() : QString();
    return 0;
}

void unmap_file(Range &range, void *begin) { munmap(begin, range.size); }

#endif

/** Is called when the memory at an address can't be read. @return Whether it can be read now. */
bool repair(std::uintptr_t address) {
    for (Range &range : ranges) {
        const std::uintptr_t begin = range.begin.load(std::memory_order_acquire);
        if (!begin || address < begin || address - begin >= range.size) continue;
        /* before the zeros are there, so that whoever has read them finds it */
        range.has_failed = true;
        return replace_part(range, address);
    }
    return false;
}

}  // namespace

std::unique_ptr<MappedFile> MappedFile::open(const QString &path, QString *error) {
    std::unique_ptr<MappedFile> ret(new MappedFile);
    ret->m_path = path;
    const std::lock_guard lock(files_mutex);
#ifndef Q_OS_WIN
    the_page_size = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
#endif
    CrashHandler::setRepair(repair);

    QString problem;
    const auto range = std::ranges::find_if(ranges, [](const Range &one) { return !one.begin; });
    std::size_t size = 0;
    const std::uintptr_t begin = range == ranges.end() ? 0 : map_file(path, size, problem);
    if (!begin) {
        if (problem.isEmpty()) problem = Translations::translate("The file can't be read.");
        if (error) *error = problem;
        return nullptr;
    }
    range->has_failed = false;
    range->size = (size + page_size() - 1) / page_size() * page_size();
    range->begin.store(begin, std::memory_order_release);
    ret->m_range = static_cast<int>(range - ranges.begin());
    ret->m_data = {reinterpret_cast<const std::byte *>(begin), size};
    files.push_back(ret.get());
    return ret;
}

MappedFile::~MappedFile() {
    if (m_range < 0) return;
    const std::lock_guard lock(files_mutex);
    std::erase(files, this);
    Range &range = ranges[static_cast<std::size_t>(m_range)];
    /* nobody reads it any more, and somebody else can get these addresses at once */
    unmap_file(range, reinterpret_cast<void *>(range.begin.exchange(0)));
}

bool MappedFile::hasFailed() const { return ranges[static_cast<std::size_t>(m_range)].has_failed; }

QStringList MappedFile::failures() {
    QStringList ret;
    const std::lock_guard lock(files_mutex);
    for (auto file = files.begin(); file != files.end(); ++file) {
        if (!(*file)->hasFailed()) continue;
        const QString &path = (*file)->m_path;
        if (std::any_of(file + 1, files.end(), [&path](const MappedFile *other) { return other->m_path == path; }))
            continue;
        ret << path;
        if (std::exchange((*file)->m_is_told, true)) continue;
        qCWarning(lcMap) << "Can't read" << path << "any more, its content is empty now";
    }
    return ret;
}
