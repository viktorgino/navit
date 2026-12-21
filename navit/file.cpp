/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2011 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include "config.h"

#include "file.h"

#include <climits>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <zlib.h>
#ifdef HAVE_LZMA
#include <lzma.h>
#endif

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "attr.h"
#include "core/c_memory.h"
#include "core/logging.h"
#include "core/lru_cache.h"
#include "runtime_paths.h"
#include "zipfile.h"

namespace {

struct FileImpl : file {
    QFile device;
    QByteArray path;
    int name_id = 0;
    int version = 0;
    qint64 mapped_size = 0;
    QDateTime modified, changed;
};

FileImpl *impl(file *f) { return static_cast<FileImpl *>(f); }

struct CacheKey {
    long long offset;
    int size;
    int name_id;
    bool uncompressed;

    bool operator==(const CacheKey &) const = default;
};

struct CacheKeyHash {
    std::size_t operator()(const CacheKey &key) const {
        std::size_t hash = std::hash<long long>()(key.offset);
        for (const int part : {key.size, key.name_id * 2 + key.uncompressed})
            hash ^= std::hash<int>()(part) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
        return hash;
    }
};

using Buffer = std::unique_ptr<unsigned char[]>;

/** The data of all files, so that the maps share its capacity */
class FileCache {
   public:
    unsigned char *find(const CacheKey &key) {
        Cache::Entry *entry = m_cache.find(key);
        return entry ? use(entry) : nullptr;
    }

    unsigned char *insert(const CacheKey &key, Buffer data, int size) {
        return use(m_cache.insert(key, std::move(data), size));
    }

    void release(const unsigned char *data) {
        const auto found = m_used.find(data);
        if (found == m_used.end()) {
            qCCritical(lcCore) << "The data doesn't belong to the file cache" << static_cast<const void *>(data);
            return;
        }
        if (!m_cache.release(found->second)) m_used.erase(found);
    }

    bool contains(const CacheKey &key) const { return m_cache.contains(key); }

    void remove(const CacheKey &key) { m_cache.remove(key); }

    void remove(const unsigned char *data) {
        if (const auto found = m_used.find(data); found != m_used.end()) {
            const CacheKey key = found->second->key;
            m_cache.remove(key);
        }
        release(data);
    }

    void set_capacity(std::size_t capacity) { m_cache.set_capacity(capacity); }

    /** Get a number for a file. It's another one if the file has changed, so that no old data is found */
    int name_id(const QByteArray &path, qint64 size, qint64 modified) {
        const std::string key = path.toStdString() + '\n' + std::to_string(size) + '\n' + std::to_string(modified);
        return m_names.try_emplace(key, int(m_names.size()) + 1).first->second;
    }

   private:
    using Cache = LruCache<CacheKey, Buffer, CacheKeyHash>;

    unsigned char *use(Cache::Entry *entry) {
        unsigned char *data = entry->value.get();
        m_used.insert_or_assign(data, entry);
        return data;
    }

    Cache m_cache{CACHE_SIZE};
    std::unordered_map<const unsigned char *, Cache::Entry *> m_used;
    std::unordered_map<std::string, int> m_names;
};

std::unique_ptr<FileCache> file_cache;

/** Protects the cache and the positions of the files, so that maps can be read from several threads */
std::mutex file_lock;

bool is_mapped(const file *f, const unsigned char *data) {
    return f->begin && data >= f->begin && (data < f->end || data == f->begin);
}

bool read_at(FileImpl *f, long long offset, void *data, int size) {
    return size >= 0 && f->device.seek(offset) && f->device.read(static_cast<char *>(data), size) == size;
}

const attr *find_option(attr **options, enum attr_type type) { return options ? attr_search(options, type) : nullptr; }

bool inflate_data(unsigned char *dest, int dest_size, const unsigned char *source, int size) {
    z_stream stream{};
    stream.next_in = const_cast<Bytef *>(source);
    stream.avail_in = size;
    stream.next_out = dest;
    stream.avail_out = dest_size;
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
    const int result = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    return result == Z_STREAM_END;
}

bool uncompress(unsigned char *dest, int dest_size, const unsigned char *source, int size, int method) {
    switch (method) {
        case ZIP_COMPRESSION_STORED:
            if (size > dest_size) {
                qCCritical(lcCore) << "stored size" << size << "exceeds uncompressed size" << dest_size;
                return false;
            }
            std::memcpy(dest, source, size);
            return true;
        case ZIP_COMPRESSION_DEFLATE:
            if (inflate_data(dest, dest_size, source, size)) return true;
            qCCritical(lcCore) << "uncompress failed";
            return false;
#ifdef HAVE_LZMA
        case ZIP_COMPRESSION_LZMA: {
            size_t in_position = 0, out_position = 0;
            uint64_t memory_limit = UINT64_MAX;
            if (lzma_stream_buffer_decode(
                    &memory_limit, 0, nullptr, source, &in_position, size, dest, &out_position, dest_size) == LZMA_OK)
                return true;
            qCCritical(lcCore) << "lzma uncompress failed";
            return false;
        }
#endif
        default:
            qCCritical(lcCore) << "unsupported compression method" << method;
            return false;
    }
}

}  // namespace

/**
 * @brief Open a file
 *
 * @param options attr_readwrite to be able to write, attr_create to create the file or remove its content, attr_cache
 *                (default 1) to keep the data that is read. Files with an attr_url aren't supported at the moment.
 * @return NULL if it can't be opened
 */
struct file *file_create(const char *name, struct attr **options) {
    if (const attr *url = find_option(options, attr_url)) {
        qCWarning(lcCore) << "Downloading isn't supported:" << url->u.str;
        return nullptr;
    }
    QIODevice::OpenMode mode = QIODevice::ReadOnly | QIODevice::Unbuffered;
    if (const attr *readwrite = find_option(options, attr_readwrite); readwrite && readwrite->u.num) {
        const attr *create = find_option(options, attr_create);
        mode = QIODevice::ReadWrite | QIODevice::Unbuffered;
        mode |= create && create->u.num ? QIODevice::Truncate : QIODevice::ExistingOnly;
    }

    auto ret = std::make_unique<FileImpl>();
    ret->path = name;
    ret->name = ret->path.data();
    ret->device.setFileName(NavitPaths::decode(name));
    if (!ret->device.open(mode)) return nullptr;
    ret->size = ret->device.size();
    const attr *cache = find_option(options, attr_cache);
    ret->cache = !cache || cache->u.num;

    const qint64 modified = ret->device.fileTime(QFileDevice::FileModificationTime).toMSecsSinceEpoch();
    std::lock_guard lock(file_lock);
    if (file_cache)
        ret->name_id = file_cache->name_id(ret->path, ret->size, modified);
    else
        ret->cache = 0;
    return ret.release();
}

/** Close a file. Data that was read from the mapped file becomes invalid */
void file_destroy(struct file *f) { delete impl(f); }

long long file_size(struct file *file) { return file->size; }

/**
 * @brief Map a file to the memory, so that its data doesn't need to be copied
 *
 * The data can be changed, this doesn't change the file.
 *
 * @return False if that isn't possible, for example because the address space is too small. The file can still be read.
 */
int file_mmap(struct file *file) {
    FileImpl *f = impl(file);
    std::lock_guard lock(file_lock);
    if (f->begin) return 1;
    unsigned char *data = f->device.map(0, f->size, QFileDevice::MapPrivateOption);
    if (!data) {
        qCWarning(lcCore) << "Can't map" << f->name << f->device.errorString();
        return 0;
    }
    f->mapped_size = f->size;
    f->end = data + f->size;
    f->begin = data;
    return 1;
}

/** @return NULL if the file doesn't have that much data. Otherwise it has to be freed with file_data_free() */
unsigned char *file_data_read(struct file *file, long long offset, int size) {
    FileImpl *f = impl(file);
    if (f->begin) return offset >= 0 && size >= 0 && offset + size <= f->size ? f->begin + offset : nullptr;
    std::lock_guard lock(file_lock);
    if (!f->cache) {
        auto *data = static_cast<unsigned char *>(c_alloc(size));
        if (read_at(f, offset, data, size)) return data;
        c_free(data);
        return nullptr;
    }
    const CacheKey key{offset, size, f->name_id, false};
    if (unsigned char *data = file_cache->find(key)) return data;
    auto data = std::make_unique_for_overwrite<unsigned char[]>(size > 0 ? size : 1);
    return read_at(f, offset, data.get(), size) ? file_cache->insert(key, std::move(data), size) : nullptr;
}

/**
 * @brief Read compressed data
 *
 * @param size Size of the data in the file
 * @param size_uncomp Size of the data that is returned
 * @param method ZIP_COMPRESSION_*
 */
unsigned char *file_data_read_method(struct file *file, long long offset, int size, int size_uncomp, int method) {
    if (size < 0 || size_uncomp < 0) return nullptr;
    FileImpl *f = impl(file);
    const CacheKey key{offset, size, f->name_id, true};
    std::vector<unsigned char> compressed(size);
    {
        std::lock_guard lock(file_lock);
        if (f->cache)
            if (unsigned char *data = file_cache->find(key)) return data;
        if (!read_at(f, offset, compressed.data(), size)) return nullptr;
    }

    /* this takes most of the time, other threads can go on meanwhile */
    if (!f->cache) {
        auto *data = static_cast<unsigned char *>(c_alloc(size_uncomp));
        std::memset(data, 0, size_uncomp);
        if (uncompress(data, size_uncomp, compressed.data(), size, method)) return data;
        c_free(data);
        return nullptr;
    }
    auto data = std::make_unique<unsigned char[]>(size_uncomp > 0 ? size_uncomp : 1);
    if (!uncompress(data.get(), size_uncomp, compressed.data(), size, method)) return nullptr;

    std::lock_guard lock(file_lock);
    /* another thread may have been faster */
    if (unsigned char *other = file_cache->contains(key) ? file_cache->find(key) : nullptr) return other;
    return file_cache->insert(key, std::move(data), size_uncomp);
}

/** Remove data from the cache, so that it is read from the file again */
void file_data_flush(struct file *file, long long offset, int size) {
    std::lock_guard lock(file_lock);
    if (file->cache) file_cache->remove({offset, size, impl(file)->name_id, false});
}

int file_data_write(struct file *file, long long offset, int size, const void *data) {
    FileImpl *f = impl(file);
    std::lock_guard lock(file_lock);
    if (f->cache) file_cache->remove({offset, size, f->name_id, false});
    if (size < 0 || !f->device.seek(offset) || f->device.write(static_cast<const char *>(data), size) != size) return 0;
    if (f->size < offset + size) f->size = offset + size;
    return 1;
}

void file_data_free(struct file *file, unsigned char *data) {
    if (!data || is_mapped(file, data)) return;
    if (!file->cache) return c_free(data);
    std::lock_guard lock(file_lock);
    if (file_cache) file_cache->release(data);
}

/** Free data and remove it from the cache, for example because it has been changed */
void file_data_remove(struct file *file, unsigned char *data) {
    if (!data || is_mapped(file, data)) return;
    if (!file->cache) return c_free(data);
    std::lock_guard lock(file_lock);
    if (file_cache) file_cache->remove(data);
}

/** Read a whole file. @param[out] buffer Has to be freed with g_free() */
int file_get_contents(const char *name, unsigned char **buffer, int *size) {
    QFile device(NavitPaths::decode(name));
    if (!device.open(QIODevice::ReadOnly) || device.size() > INT_MAX) return 0;
    const QByteArray content = device.readAll();
    if (content.size() != device.size()) return 0;
    *buffer = reinterpret_cast<unsigned char *>(c_string({content.constData(), std::size_t(content.size())}));
    *size = content.size();
    return 1;
}

/**
 * @brief Find out whether a file has changed
 *
 * @param mode 1: check the open file, 2: check the file that has the name now, 3: check whether the file has grown
 * @return A number that is increased if the file has to be opened again
 */
int file_version(struct file *file, int mode) {
    FileImpl *f = impl(file);
    std::lock_guard lock(file_lock);
    if (mode == 3) {
        const qint64 size = f->device.size();
        if (f->begin && size > f->mapped_size)
            f->version++;
        else {
            f->size = size;
            if (f->begin) f->end = f->begin + size;
        }
        return f->version;
    }
    const QFileInfo info(f->device.fileName());
    const auto get_time = [&](QFileDevice::FileTime type) {
        return mode == 2 ? info.fileTime(type) : f->device.fileTime(type);
    };
    const QDateTime modified = get_time(QFileDevice::FileModificationTime);
    const QDateTime changed = get_time(QFileDevice::FileMetadataChangeTime);
    if (!f->version || modified != f->modified || changed != f->changed) {
        f->modified = modified;
        f->changed = changed;
        f->version++;
        qCDebug(lcCore) << f->name << "now version" << f->version;
    }
    return f->version;
}

/*
 * The map driver can download missing parts of a map. The code for the connection has never been part of the CMake
 * builds, a new one belongs to the port of the map driver.
 */
int file_request(struct file *, struct attr **) { return 0; }

char *file_http_header(struct file *, const char *) { return nullptr; }

unsigned char *file_data_read_special(struct file *, int, int *size_ret) {
    *size_ret = -1;
    return nullptr;
}

int file_exists(const char *name) { return name && QFileInfo::exists(NavitPaths::decode(name)); }

int file_is_dir(const char *name) { return name && QFileInfo(NavitPaths::decode(name)).isDir(); }

int file_is_reg(const char *name) { return name && QFileInfo(NavitPaths::decode(name)).isFile(); }

/**
 * @brief Create a folder
 *
 * @param pflag 0: only the last folder of the path, 1: also the ones that contain it, 2: the ones for a file with that
 *              name
 * @return 0 for success, also if it already exists
 */
int file_mkdir(const char *name, int pflag) {
    if (!name) return -1;
    QString path = NavitPaths::decode(name);
    if (pflag == 2) path = QFileInfo(path).path();
    if (QFileInfo(path).isDir()) return 0;
    return (pflag ? QDir().mkpath(path) : QDir().mkdir(path)) ? 0 : -1;
}

struct file_wordexp {
    std::vector<QByteArray> matches;
    std::vector<char *> array;
};

/** Replace variables and wildcards in a path, see NavitPaths::expand(). There is always at least one result */
struct file_wordexp *file_wordexp_new(const char *pattern) {
    auto *ret = new file_wordexp;
    for (const QString &path : NavitPaths::expand(NavitPaths::decode(pattern)))
        ret->matches.push_back(NavitPaths::encode(path));
    for (QByteArray &match : ret->matches) ret->array.push_back(match.data());
    ret->array.push_back(nullptr);
    return ret;
}

int file_wordexp_get_count(struct file_wordexp *wexp) { return wexp ? int(wexp->matches.size()) : 0; }

char **file_wordexp_get_array(struct file_wordexp *wexp) { return wexp ? wexp->array.data() : nullptr; }

void file_wordexp_destroy(struct file_wordexp *wexp) { delete wexp; }

/** Set how many bytes the data of all files may need */
int file_set_cache_size(int cache_size) {
    std::lock_guard lock(file_lock);
    if (!file_cache || cache_size < 0) return 0;
    file_cache->set_capacity(cache_size);
    return 1;
}

void file_init(void) {
    std::lock_guard lock(file_lock);
    if (!file_cache) file_cache = std::make_unique<FileCache>();
}

void file_deinit(void) {
    std::lock_guard lock(file_lock);
    file_cache.reset();
}
