#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

#include <QFile>
#include <QString>

#include "core/lru_cache.h"
#include "core/mapped_file.h"

/**
 * @brief The data that was read from the files last
 *
 * All files share one, so that the maps share its capacity. It can be used by several threads.
 */
class FileCache {
   public:
    struct Key {
        qint64 offset;
        int size;       /**< In the file */
        int file;       /**< See fileId() */
        int plain_size; /**< If it was uncompressed, otherwise -1. Less than that is a kind of CachedFile::make(). */

        bool operator==(const Key &) const = default;
    };
    using Buffer = std::unique_ptr<unsigned char[]>;

    /** @return The one of the program. It exists as long as something uses it. */
    static std::shared_ptr<FileCache> instance();

    /** Enough for the streets around the vehicle in a large city, see docs/configuration/advanced.rst */
    static constexpr std::size_t default_capacity = 24 << 20;

    /** How many bytes the data may need, data that is in use is kept in any case */
    void setCapacity(std::size_t capacity);
    std::size_t capacity() const;

    /** @return A number for a file. It is another one if the file has changed, so that no old data is found. */
    int fileId(const QString &path, qint64 size, qint64 modified);

   private:
    friend class CachedFile;
    struct KeyHash {
        std::size_t operator()(const Key &key) const;
    };
    using Cache = LruCache<Key, Buffer, KeyHash>;

    FileCache();

    /** @return `nullptr` if there is no data. Otherwise it has to be released. */
    Cache::Entry *find(const Key &key);
    Cache::Entry *insert(const Key &key, Buffer data, std::size_t size);
    void release(Cache::Entry *entry);

    mutable std::mutex m_mutex;
    Cache m_cache;
    std::unordered_map<std::string, int> m_ids;
};

/**
 * @brief A file that is read by offset, it is never changed
 *
 * Several threads can read at the same time.
 */
class CachedFile {
   public:
    /* The compression methods of a zip file */
    static constexpr int stored = 0;
    static constexpr int deflate = 8;
    static constexpr int lzma = 14; /**< Only if Navit is built with it */

    /** @brief A part of the file, must not exist longer than the file */
    class Data {
       public:
        Data() = default;
        Data(Data &&other) noexcept { swap(other); }
        Data &operator=(Data &&other) noexcept {
            Data(std::move(other)).swap(*this);
            return *this;
        }
        ~Data() {
            if (m_entry) m_cache->release(m_entry);
        }

        /** Whether it could be read */
        explicit operator bool() const { return m_bytes != nullptr; }
        const unsigned char *bytes() const { return m_bytes; }
        std::size_t size() const { return m_size; }

       private:
        friend class CachedFile;
        Data(const unsigned char *mapped, std::size_t size) : m_bytes(mapped), m_size(size) {}
        Data(FileCache &cache, FileCache::Cache::Entry *entry)
            : m_bytes(entry->value.get()), m_size(entry->cost()), m_cache(&cache), m_entry(entry) {}
        void swap(Data &other) noexcept {
            std::swap(m_bytes, other.m_bytes);
            std::swap(m_size, other.m_size);
            std::swap(m_cache, other.m_cache);
            std::swap(m_entry, other.m_entry);
        }

        const unsigned char *m_bytes = nullptr;
        std::size_t m_size = 0;
        FileCache *m_cache = nullptr;
        FileCache::Cache::Entry *m_entry = nullptr;
    };

    /** @return `nullptr` if the file can't be read */
    static std::unique_ptr<CachedFile> open(const QString &path);

    qint64 size() const { return m_size; }

    /**
     * @brief Map the file to the memory, so that read() doesn't need to copy its data
     *
     * Has to be called before other threads use the file.
     *
     * @return `false` if that isn't possible, for example because the address space is too small. The file can still be
     * read.
     */
    bool map();

    /** @return Nothing if the file doesn't have that much data, or if it can't be read any more */
    Data read(qint64 offset, int size) const;

    /**
     * @brief Read data and uncompress it
     *
     * @param size Size of the data in the file
     * @param plain_size Size of the data that is returned
     * @param method One of the methods above
     */
    Data read(qint64 offset, int size, int plain_size, int method) const;

    /** @brief What was made of a part of the file */
    struct Made {
        FileCache::Buffer bytes; /**< Aligned for all basic types. There is nothing if the part is damaged. */
        std::size_t size = 0;
    };
    using Maker = std::function<Made(std::span<const unsigned char> part)>;

    /**
     * @brief Get what a function makes of a part of the file, like the decoded content of a tile
     *
     * Only the result is kept in the cache, not the part. If several threads need the same at the same time, one of
     * them makes it and the others wait for it.
     *
     * @param kind What is made of it, from 0. A damaged file can use the same part for different things.
     * @param maker Isn't called if the cache has the result, or if the part can't be read. It must not use this
     * function.
     */
    Data make(qint64 offset, int size, int kind, const Maker &maker) const;

   private:
    CachedFile() = default;
    bool contains(qint64 offset, int size) const { return offset >= 0 && size >= 0 && offset <= m_size - size; }
    bool readAt(qint64 offset, unsigned char *data, int size) const;

    std::shared_ptr<FileCache> m_cache;
    mutable std::mutex m_mutex; /**< Protects the position of #m_file */
    mutable QFile m_file;
    qint64 m_size = 0;
    std::unique_ptr<MappedFile> m_mapped;
    int m_id = 0;
    /** Who makes something locks one of them, which one depends on the offset. Others are rarely in the way. */
    mutable std::array<std::mutex, 16> m_makers;
};
