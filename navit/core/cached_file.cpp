#include "core/cached_file.h"

#include <cstdint>
#include <cstring>
#include <vector>

#include <zlib.h>

#include <QDateTime>

#include "config.h"
#include "core/logging.h"
#include "core/read_failures.h"

#ifdef HAVE_LZMA
#include <lzma.h>
#endif

namespace {

bool inflate_data(unsigned char *plain, int plain_size, const std::vector<unsigned char> &data) {
    z_stream stream{};
    stream.next_in = const_cast<Bytef *>(data.data());
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = plain;
    stream.avail_out = static_cast<uInt>(plain_size);
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
    const int result = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    return result == Z_STREAM_END && !stream.avail_out;
}

bool uncompress(unsigned char *plain, int plain_size, const std::vector<unsigned char> &data, int method) {
    switch (method) {
        case CachedFile::stored:
            if (data.size() != static_cast<std::size_t>(plain_size)) {
                qCCritical(lcMap) << "stored size" << data.size() << "isn't the uncompressed size" << plain_size;
                return false;
            }
            std::memcpy(plain, data.data(), data.size());
            return true;
        case CachedFile::deflate:
            if (inflate_data(plain, plain_size, data)) return true;
            qCCritical(lcMap) << "uncompress failed";
            return false;
#ifdef HAVE_LZMA
        case CachedFile::lzma: {
            std::size_t in_position = 0, out_position = 0;
            std::uint64_t memory_limit = UINT64_MAX;
            if (lzma_stream_buffer_decode(
                    &memory_limit, 0, nullptr, data.data(), &in_position, data.size(), plain, &out_position,
                    static_cast<std::size_t>(plain_size)) == LZMA_OK &&
                out_position == static_cast<std::size_t>(plain_size))
                return true;
            qCCritical(lcMap) << "lzma uncompress failed";
            return false;
        }
#endif
        default:
            qCCritical(lcMap) << "unsupported compression method" << method;
            return false;
    }
}

FileCache::Buffer make_buffer(int size) {
    return std::make_unique_for_overwrite<unsigned char[]>(size > 0 ? static_cast<std::size_t>(size) : 1);
}

}  // namespace

std::size_t FileCache::KeyHash::operator()(const Key &key) const {
    std::size_t hash = std::hash<qint64>()(key.offset);
    for (const int part : {key.size, key.file, key.plain_size})
        hash ^= std::hash<int>()(part) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
    return hash;
}

FileCache::FileCache() : m_cache(default_capacity) {}

std::shared_ptr<FileCache> FileCache::instance() {
    static const std::shared_ptr<FileCache> cache(new FileCache);
    return cache;
}

void FileCache::setCapacity(std::size_t capacity) {
    std::lock_guard lock(m_mutex);
    m_cache.set_capacity(capacity);
}

std::size_t FileCache::capacity() const {
    std::lock_guard lock(m_mutex);
    return m_cache.capacity();
}

int FileCache::fileId(const QString &path, qint64 size, qint64 modified) {
    const std::string key = path.toStdString() + '\n' + std::to_string(size) + '\n' + std::to_string(modified);
    std::lock_guard lock(m_mutex);
    return m_ids.try_emplace(key, static_cast<int>(m_ids.size()) + 1).first->second;
}

FileCache::Cache::Entry *FileCache::find(const Key &key) {
    std::lock_guard lock(m_mutex);
    return m_cache.find(key);
}

FileCache::Cache::Entry *FileCache::insert(const Key &key, Buffer data, std::size_t size) {
    std::lock_guard lock(m_mutex);
    /* another thread may have been faster */
    if (m_cache.contains(key)) return m_cache.find(key);
    return m_cache.insert(key, std::move(data), size);
}

void FileCache::release(Cache::Entry *entry) {
    std::lock_guard lock(m_mutex);
    m_cache.release(entry);
}

std::unique_ptr<CachedFile> CachedFile::open(const QString &path) {
    std::unique_ptr<CachedFile> ret(new CachedFile);
    ret->m_file.setFileName(path);
    if (!ret->m_file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return nullptr;
    ret->m_size = ret->m_file.size();
    ret->m_cache = FileCache::instance();
    const QDateTime modified = ret->m_file.fileTime(QFileDevice::FileModificationTime);
    ret->m_id = ret->m_cache->fileId(path, ret->m_size, modified.toMSecsSinceEpoch());
    return ret;
}

bool CachedFile::map() {
    if (m_mapped) return true;
    QString error;
    std::unique_ptr<MappedFile> mapped = MappedFile::open(m_file.fileName(), &error);
    if (!mapped) qCWarning(lcMap) << "Can't map" << m_file.fileName() << error;
    /* somebody can have replaced it since it was opened */
    if (!mapped || mapped->data().size() != static_cast<std::size_t>(m_size)) return false;
    m_mapped = std::move(mapped);
    return true;
}

bool CachedFile::readAt(qint64 offset, unsigned char *data, int size) const {
    std::lock_guard lock(m_mutex);
    if (m_file.seek(offset) && m_file.read(reinterpret_cast<char *>(data), size) == size) return true;
    /* it had this part when it was opened */
    ReadFailures::report(m_file.fileName());
    return false;
}

CachedFile::Data CachedFile::read(qint64 offset, int size) const {
    if (!contains(offset, size)) return {};
    if (m_mapped) {
        if (m_mapped->hasFailed()) return {};
        const std::byte *data = m_mapped->data().data() + offset;
        return {reinterpret_cast<const unsigned char *>(data), static_cast<std::size_t>(size)};
    }
    const FileCache::Key key{offset, size, m_id, -1};
    if (FileCache::Cache::Entry *entry = m_cache->find(key)) return {*m_cache, entry};
    FileCache::Buffer data = make_buffer(size);
    if (!readAt(offset, data.get(), size)) return {};
    return {*m_cache, m_cache->insert(key, std::move(data), static_cast<std::size_t>(size))};
}

CachedFile::Data CachedFile::read(qint64 offset, int size, int plain_size, int method) const {
    if (!contains(offset, size) || plain_size < 0) return {};
    const FileCache::Key key{offset, size, m_id, plain_size};
    if (FileCache::Cache::Entry *entry = m_cache->find(key)) return {*m_cache, entry};
    std::vector<unsigned char> compressed(static_cast<std::size_t>(size));
    if (!readAt(offset, compressed.data(), size)) return {};
    FileCache::Buffer data = make_buffer(plain_size);
    if (!uncompress(data.get(), plain_size, compressed, method)) return {};
    return {*m_cache, m_cache->insert(key, std::move(data), static_cast<std::size_t>(plain_size))};
}

CachedFile::Data CachedFile::make(qint64 offset, int size, int kind, const Maker &maker) const {
    if (!contains(offset, size) || kind < 0) return {};
    const FileCache::Key key{offset, size, m_id, -2 - kind};
    if (FileCache::Cache::Entry *entry = m_cache->find(key)) return {*m_cache, entry};
    std::lock_guard lock(m_makers[static_cast<quint64>(offset) * 0x9e3779b97f4a7c15 >> 60]);
    if (FileCache::Cache::Entry *entry = m_cache->find(key)) return {*m_cache, entry};
    const FileCache::Buffer part = make_buffer(size);
    if (!readAt(offset, part.get(), size)) return {};
    Made made = maker({part.get(), static_cast<std::size_t>(size)});
    if (!made.bytes) return {};
    return {*m_cache, m_cache->insert(key, std::move(made.bytes), made.size)};
}
