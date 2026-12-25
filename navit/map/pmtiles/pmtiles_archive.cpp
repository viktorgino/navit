#include "pmtiles_archive.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

#include <zlib.h>

#include <QtEndian>

#include "core/logging.h"
#include "protobuf_reader.h"

namespace {

constexpr int header_size = 127;
/* the values of the fields for the compression */
constexpr int compression_none = 1;
constexpr int compression_gzip = 2;
constexpr int type_vector = 1;

/** The parts can't be bigger, compressed or not, and also not the entries of a directory in the memory. This prevents
 * that a damaged map needs a lot of it. */
constexpr quint64 max_tile_size = 32 << 20;
constexpr quint64 max_directory_size = 8 << 20;
/** How many directories refer to another one, there is only one level in practice */
constexpr int max_levels = 4;

/* what CachedFile::make() is used for */
constexpr int made_directory = 0;
constexpr int made_tile = 1;

using Bytes = std::span<const unsigned char>;

/** @brief The content of a part of the file */
class Content {
   public:
    /** @param compressed Whether it was compressed with gzip */
    Content(Bytes part, bool compressed, quint64 max_size) {
        if (compressed)
            uncompress(part, max_size);
        else
            m_bytes = part;
    }

    /** Nothing if it is damaged or too big, this also checks the checksum */
    const std::optional<Bytes> &bytes() const { return m_bytes; }

   private:
    std::unique_ptr<unsigned char[]> m_buffer;
    std::optional<Bytes> m_bytes;

    void uncompress(Bytes part, quint64 max_size) {
        constexpr std::size_t frame_size = 18; /* header and trailer */
        if (part.size() < frame_size) return;
        const quint32 size = qFromLittleEndian<quint32>(part.data() + part.size() - 4);
        /* the best compression is 1032:1 */
        if (size > max_size || size / 1032 > part.size()) return;
        m_buffer = std::make_unique_for_overwrite<unsigned char[]>(std::max<std::size_t>(size, 1));
        z_stream stream{};
        stream.next_in = const_cast<Bytef *>(part.data());
        stream.avail_in = static_cast<uInt>(part.size());
        stream.next_out = m_buffer.get();
        stream.avail_out = size;
        if (inflateInit2(&stream, MAX_WBITS + 16) != Z_OK) return;
        const int result = inflate(&stream, Z_FINISH);
        inflateEnd(&stream);
        if (result == Z_STREAM_END && !stream.avail_out) m_bytes = Bytes(m_buffer.get(), size);
    }
};

}  // namespace

std::unique_ptr<PmtilesArchive> PmtilesArchive::open(const QString &path, QString &error) {
    std::unique_ptr<CachedFile> file = CachedFile::open(path);
    if (!file) {
        error = QStringLiteral("the file can't be read");
        return nullptr;
    }
    std::unique_ptr<PmtilesArchive> ret(new PmtilesArchive(path, std::move(file)));
    error = ret->readHeader();
    return error.isEmpty() ? std::move(ret) : nullptr;
}

QString PmtilesArchive::readHeader() {
    const CachedFile::Data data = m_file->read(0, header_size);
    if (!data || std::memcmp(data.bytes(), "PMTiles", 7)) return QStringLiteral("the file is not a map");
    const unsigned char *header = data.bytes();
    if (header[7] != 3)
        return QStringLiteral("the archive has version %1, this Navit can only read version 3").arg(header[7]);
    if (header[99] != type_vector) return QStringLiteral("the map has no vector tiles");
    for (const int offset : {97, 98}) {
        if (header[offset] != compression_none && header[offset] != compression_gzip)
            return QStringLiteral("the map has an unknown compression");
    }
    m_directories_compressed = header[97] == compression_gzip;
    m_tiles_compressed = header[98] == compression_gzip;

    const auto section = [&](int offset) {
        return Section{qFromLittleEndian<quint64>(header + offset), qFromLittleEndian<quint64>(header + offset + 8)};
    };
    const Section file{0, static_cast<quint64>(m_file->size())}, root = section(8);
    m_leaves = section(40);
    m_tiles = section(56);
    for (const Section &part : {root, m_leaves, m_tiles}) {
        if (!file.contains(part.offset, part.size)) return QStringLiteral("a part of the file is missing");
    }

    const int min_zoom = header[100];
    m_max_zoom = header[101];
    if (min_zoom > m_max_zoom || m_max_zoom > TileAddress::max_zoom)
        return QStringLiteral("the zoom levels %1 to %2 are not supported").arg(min_zoom).arg(m_max_zoom);

    m_root = readDirectory(root.offset, root.size);
    if (entries(m_root).empty()) return QStringLiteral("the directory is damaged");
    for (int zoom = min_zoom; zoom <= m_max_zoom; zoom++) {
        const std::optional<std::uint64_t> tile = nextTile(TileAddress::firstNumber(zoom));
        if (tile && *tile < TileAddress::firstNumber(zoom + 1)) m_zooms.push_back(zoom);
    }
    return m_zooms.empty() ? QStringLiteral("the map is empty") : QString();
}

int PmtilesArchive::zoomFor(int order) const {
    const auto zoom = std::ranges::lower_bound(m_zooms, order);
    return zoom == m_zooms.end() ? m_zooms.back() : *zoom;
}

void PmtilesArchive::report(const QString &problem) const {
    if (m_reported.exchange(true)) return;
    qCCritical(lcMap).noquote() << "Some parts of the map" << m_path << "are missing:" << problem;
}

std::vector<std::uint64_t> PmtilesArchive::damagedTiles() const {
    if (!m_has_damaged) return {};
    std::lock_guard lock(m_damaged_mutex);
    return {m_damaged.begin(), m_damaged.end()};
}

void PmtilesArchive::addDamaged(std::uint64_t number) const {
    std::lock_guard lock(m_damaged_mutex);
    m_damaged.insert(number);
    m_has_damaged = true;
}

std::span<const PmtilesArchive::Entry> PmtilesArchive::entries(const Directory &directory) {
    return {reinterpret_cast<const Entry *>(directory.bytes()), directory.size() / sizeof(Entry)};
}

const PmtilesArchive::Entry *PmtilesArchive::entryFor(const Directory &directory, std::uint64_t number) {
    const std::span<const Entry> all = entries(directory);
    const auto after = std::ranges::upper_bound(all, number, {}, &Entry::tile);
    return after == all.begin() ? nullptr : &*std::prev(after);
}

PmtilesArchive::Directory PmtilesArchive::readDirectory(quint64 offset, quint64 size) const {
    if (size > max_directory_size) return {};
    return m_file->make(static_cast<qint64>(offset), static_cast<int>(size), made_directory, [this](Bytes part) {
        CachedFile::Made ret = decodeDirectory(part);
        /* also kept if it is damaged, otherwise it would be read again and again */
        return ret.bytes ? std::move(ret) : CachedFile::Made{std::make_unique<unsigned char[]>(1), 0};
    });
}

CachedFile::Made PmtilesArchive::decodeDirectory(Bytes part) const {
    const Content content(part, m_directories_compressed, max_directory_size);
    if (!content.bytes()) return {};
    /* first the number of entries, and then one column after the other */
    ProtobufReader columns(*content.bytes());
    const std::uint64_t count = columns.varint();
    /* each of the four columns needs at least a byte for an entry */
    if (columns.failed() || count > columns.left() / 4 || count > max_directory_size / sizeof(Entry)) return {};
    CachedFile::Made ret;
    ret.size = static_cast<std::size_t>(count) * sizeof(Entry);
    ret.bytes = std::make_unique_for_overwrite<unsigned char[]>(std::max<std::size_t>(ret.size, 1));
    const std::span list(reinterpret_cast<Entry *>(ret.bytes.get()), static_cast<std::size_t>(count));
    std::ranges::uninitialized_default_construct(list);

    quint64 tile = 0;
    for (Entry &entry : list) {
        const quint64 step = columns.varint();
        if (step > UINT64_MAX - tile) return {};
        entry.tile = tile += step;
    }
    quint64 next = TileAddress::firstNumber(m_max_zoom + 1);
    for (std::size_t i = list.size(); i--; next = list[i].tile) {
        /* they have to be sorted */
        if (list[i].tile >= next) return {};
    }
    for (std::size_t i = 0; i < list.size(); i++) {
        const quint64 run = columns.varint();
        const quint64 end = i + 1 < list.size() ? list[i + 1].tile : TileAddress::firstNumber(m_max_zoom + 1);
        if (run > end - list[i].tile) return {};
        list[i].run = static_cast<quint32>(run);
    }
    for (Entry &entry : list) {
        const quint64 size = columns.varint();
        if (!size || size > max_tile_size) return {};
        entry.size = static_cast<quint32>(size);
    }
    const Entry *last = nullptr;
    for (Entry &entry : list) {
        const quint64 value = columns.varint();
        if (!value && !last) return {};
        /* 0 is directly after the entry before */
        entry.offset = value ? value - 1 : last->offset + last->size;
        if (!(entry.run ? m_tiles : m_leaves).contains(entry.offset, entry.size)) return {};
        last = &entry;
    }
    return columns.failed() ? CachedFile::Made() : std::move(ret);
}

PmtilesArchive::Directory PmtilesArchive::readLeaf(const Entry &entry) const {
    Directory ret = readDirectory(m_leaves.offset + entry.offset, entry.size);
    if (entries(ret).empty()) report(QStringLiteral("a directory can't be read"));
    return ret;
}

std::optional<std::uint64_t> PmtilesArchive::nextTile(
    const Directory &directory, std::uint64_t number, int level) const {
    const Entry *entry = entryFor(directory, number);
    if (entry && entry->run) {
        if (number - entry->tile < entry->run) return number;
    }
    else if (entry && level < max_levels) {
        if (const std::optional<std::uint64_t> ret = nextTile(readLeaf(*entry), number, level + 1)) return ret;
    }
    /* a directory begins with the tile that its entry has */
    const std::span<const Entry> all = entries(directory);
    const std::size_t after = entry ? entry - all.data() + 1 : 0;
    return after < all.size() ? std::make_optional<std::uint64_t>(all[after].tile) : std::nullopt;
}

std::optional<VectorTile> PmtilesArchive::read(const TileAddress &tile) const {
    const quint64 number = tile.number();
    const Entry *entry = entryFor(m_root, number);
    Directory leaf;
    for (int level = 0; entry && !entry->run; level++) {
        if (level == max_levels) {
            report(QStringLiteral("the directories refer to each other"));
            return std::nullopt;
        }
        leaf = readLeaf(*entry);
        entry = entryFor(leaf, number);
    }
    if (!entry || number - entry->tile >= entry->run) return std::nullopt;

    const auto report_tile = [&](const char *problem) {
        report(QStringLiteral("tile %1/%2/%3: %4").arg(tile.zoom).arg(tile.x).arg(tile.y).arg(problem));
    };
    CachedFile::Data data = m_file->make(
        static_cast<qint64>(m_tiles.offset + entry->offset), static_cast<int>(entry->size), made_tile, [&](Bytes part) {
            const Content content(part, m_tiles_compressed, max_tile_size);
            const char *problem = content.bytes() ? nullptr : "it can't be uncompressed";
            /* also kept if there is nothing in it, otherwise it would be read again and again */
            CachedFile::Made ret = VectorTile::decode(content.bytes().value_or(Bytes()), problem);
            if (problem) report_tile(problem);
            return ret;
        });
    if (data) {
        VectorTile ret(std::move(data));
        /* also if it comes from the cache, another tile or another map can have the same content */
        if (ret.isDamaged()) addDamaged(number);
        return ret;
    }
    report_tile("it can't be read");
    addDamaged(number);
    return std::nullopt;
}
