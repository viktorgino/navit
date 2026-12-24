#pragma once

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>

#include <sqlite3.h>

/**
 * @brief Lets SQLite read from a disk that is as slow as an old SD card
 *
 * It knows which parts of the file were read before: these are in the memory of the system, and not slow any more. Only
 * for programs that have the library map_package_index in them, a plugin has its own SQLite. Files that are written
 * aren't slow.
 *
 * This shows how much is read, and what depends on that. A real card also has breaks of its own, and a computer with
 * such a card is slower at everything else.
 */
class SlowDisk {
   public:
    /** For the files that are opened from now on */
    static void install() {
        static const int installed = [] {
            sqlite3_initialize();
            s_real = sqlite3_vfs_find(nullptr);
            s_slow = *s_real;
            s_slow.zName = "slow_disk";
            s_slow.szOsFile = std::max<int>(sizeof(File), s_real->szOsFile);
            s_slow.pNext = nullptr;
            s_slow.xOpen = open;
            return sqlite3_vfs_register(&s_slow, 1);
        }();
        Q_UNUSED(installed)
    }

    /** @param access For each read that doesn't continue the last one, 0 for a fast disk
     * @param speed In MB/s */
    static void set(std::chrono::microseconds access, double speed = 20) {
        const std::lock_guard lock(s_mutex);
        s_access = access;
        s_speed = speed;
    }
    /** Nothing is in the memory of the system any more, like after the start of the computer */
    static void forget() {
        const std::lock_guard lock(s_mutex);
        s_known.clear();
        s_next = -1;
    }
    /** @return How many blocks of 4 kB were read for the first time since forget() */
    static std::size_t blocks() {
        const std::lock_guard lock(s_mutex);
        return s_known.size();
    }

   private:
    struct File {
        sqlite3_file base;
        sqlite3_file *real;
    };
    static constexpr sqlite3_int64 block_size = 4096;

    static inline sqlite3_vfs *s_real = nullptr;
    static inline sqlite3_vfs s_slow{};
    static inline std::mutex s_mutex; /**< For what follows */
    static inline std::set<sqlite3_int64> s_known;
    static inline sqlite3_int64 s_next = -1; /**< The block after the last one that came from the disk */
    static inline std::chrono::microseconds s_access{0};
    static inline double s_speed = 20;

    static void wait(sqlite3_int64 offset, int size) {
        const auto start = std::chrono::steady_clock::now();
        std::chrono::microseconds time{0};
        {
            const std::lock_guard lock(s_mutex);
            for (sqlite3_int64 block = offset / block_size; block * block_size < offset + size; block++) {
                if (!s_known.insert(block).second || s_access.count() == 0) continue;
                if (block != s_next) time += s_access;
                time += std::chrono::microseconds(static_cast<int>(static_cast<double>(block_size) / s_speed));
                s_next = block + 1;
            }
        }
        /* most systems can't sleep for such a short time */
        while (std::chrono::steady_clock::now() - start < time) std::this_thread::yield();
    }

    static sqlite3_file *real(sqlite3_file *file) { return reinterpret_cast<File *>(file)->real; }
    static int open(sqlite3_vfs *, const char *name, sqlite3_file *file, int flags, int *out_flags) {
        static const sqlite3_io_methods methods = [] {
            sqlite3_io_methods ret{};
            ret.iVersion = 1;
            ret.xClose = [](sqlite3_file *file) {
                const int result = real(file)->pMethods ? real(file)->pMethods->xClose(real(file)) : SQLITE_OK;
                sqlite3_free(real(file));
                return result;
            };
            ret.xRead = [](sqlite3_file *file, void *data, int size, sqlite3_int64 offset) {
                wait(offset, size);
                return real(file)->pMethods->xRead(real(file), data, size, offset);
            };
            ret.xWrite = [](sqlite3_file *, const void *, int, sqlite3_int64) { return SQLITE_READONLY; };
            ret.xTruncate = [](sqlite3_file *, sqlite3_int64) { return SQLITE_READONLY; };
            ret.xSync = [](sqlite3_file *, int) { return SQLITE_OK; };
            ret.xFileSize = [](sqlite3_file *file, sqlite3_int64 *size) {
                return real(file)->pMethods->xFileSize(real(file), size);
            };
            ret.xLock = [](sqlite3_file *file, int lock) { return real(file)->pMethods->xLock(real(file), lock); };
            ret.xUnlock = [](sqlite3_file *file, int lock) { return real(file)->pMethods->xUnlock(real(file), lock); };
            ret.xCheckReservedLock = [](sqlite3_file *file, int *result) {
                return real(file)->pMethods->xCheckReservedLock(real(file), result);
            };
            ret.xFileControl = [](sqlite3_file *file, int operation, void *argument) {
                return real(file)->pMethods->xFileControl(real(file), operation, argument);
            };
            ret.xSectorSize = [](sqlite3_file *file) { return real(file)->pMethods->xSectorSize(real(file)); };
            ret.xDeviceCharacteristics = [](sqlite3_file *file) {
                return real(file)->pMethods->xDeviceCharacteristics(real(file));
            };
            return ret;
        }();
        if (!(flags & SQLITE_OPEN_READONLY)) return s_real->xOpen(s_real, name, file, flags, out_flags);
        File *slow = reinterpret_cast<File *>(file);
        slow->base.pMethods = nullptr;
        slow->real = static_cast<sqlite3_file *>(sqlite3_malloc(s_real->szOsFile));
        if (!slow->real) return SQLITE_NOMEM;
        std::memset(slow->real, 0, static_cast<std::size_t>(s_real->szOsFile));
        const int result = s_real->xOpen(s_real, name, slow->real, flags, out_flags);
        if (result == SQLITE_OK)
            slow->base.pMethods = &methods;
        else
            sqlite3_free(slow->real);
        return result;
    }
};
