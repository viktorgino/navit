#include "pmtiles_archive.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <utility>

#include <QtEndian>
#include <QtMath>

#include "core/logging.h"
#include "protobuf_reader.h"

namespace {

constexpr int header_size = 127;
/* the values of the fields for the compression */
constexpr int compression_none = 1;
constexpr int compression_gzip = 2;
constexpr int type_vector = 1;

/** The parts can't be bigger, this prevents that a damaged map needs a lot of memory */
constexpr int max_tile_size = 32 << 20;
constexpr int max_directory_size = 64 << 20;
/** How many directories refer to another one, there is only one level in practice */
constexpr int max_levels = 4;
/** For directories that are in memory, in bytes. The one of a tile and its neighbours need less than 0.5 MB. */
constexpr std::size_t directory_capacity = 2 << 20;

constexpr int gzip_header_size = 10;
constexpr int gzip_trailer_size = 8;

/** How many bytes of a gzip member are before the compressed data, nothing if this isn't one */
std::optional<int> gzip_data_offset(std::span<const unsigned char> data) {
    enum { CheckHeader = 2, Extra = 4, Name = 8, Comment = 16 };
    if (data.size() < gzip_header_size + gzip_trailer_size) return std::nullopt;
    if (data[0] != 0x1f || data[1] != 0x8b || data[2] != 8) return std::nullopt;
    const int flags = data[3];
    std::size_t offset = gzip_header_size;
    if (flags & Extra) offset += 2 + data[offset] + 256u * data[offset + 1];
    for (const int text : {Name, Comment}) {
        if (!(flags & text)) continue;
        while (offset < data.size() && data[offset]) offset++;
        offset++;
    }
    if (flags & CheckHeader) offset += 2;
    if (offset + gzip_trailer_size > data.size()) return std::nullopt;
    return static_cast<int>(offset);
}

}  // namespace

TileRange TileRange::intersected(const TileRange &other) const {
    return {std::max(x0, other.x0), std::max(y0, other.y0), std::min(x1, other.x1), std::min(y1, other.y1)};
}

bool PmtilesArchive::Section::contains(quint64 part_offset, quint64 part_size) const {
    const auto whole = static_cast<quint64>(size);
    return part_offset <= whole && part_size <= whole - part_offset;
}

PmtilesArchive::PmtilesArchive(const QString &path) : m_path(path), m_directories(directory_capacity) {}

std::unique_ptr<PmtilesArchive> PmtilesArchive::open(const QString &path, QString &error) {
    std::unique_ptr<PmtilesArchive> ret(new PmtilesArchive(path));
    ret->m_file = CachedFile::open(path);
    if (!ret->m_file) {
        error = QStringLiteral("the file can't be read");
        return nullptr;
    }
    /* otherwise the small parts would push the tiles out of the cache of the files */
    if (sizeof(void *) > 4) ret->m_file->map();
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

    const Section file{0, m_file->size()};
    const auto section = [&](int offset) -> std::optional<Section> {
        const quint64 begin = qFromLittleEndian<quint64>(header + offset);
        const quint64 size = qFromLittleEndian<quint64>(header + offset + 8);
        if (!file.contains(begin, size)) return std::nullopt;
        return Section{static_cast<qint64>(begin), static_cast<qint64>(size)};
    };
    const std::optional<Section> root = section(8), leaves = section(40), tiles = section(56);
    if (!root || !leaves || !tiles) return QStringLiteral("a part of the file is missing");
    m_leaves = *leaves;
    m_tiles = *tiles;

    const int min_zoom = header[100];
    m_max_zoom = header[101];
    if (min_zoom > m_max_zoom || m_max_zoom > TileAddress::max_zoom)
        return QStringLiteral("the zoom levels %1 to %2 are not supported").arg(min_zoom).arg(m_max_zoom);

    const auto degrees = [&](int offset) { return qFromLittleEndian<qint32>(header + offset) / 1e7; };
    m_west = degrees(102), m_south = degrees(106), m_east = degrees(110), m_north = degrees(114);
    if (m_west > m_east || m_south > m_north) return QStringLiteral("the borders of the map are wrong");

    m_root = readDirectory(root->offset, root->size);
    if (!m_root) return QStringLiteral("the directory is damaged");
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

TileRange PmtilesArchive::tiles(int zoom) const {
    const double count = std::ldexp(1.0, zoom);
    const auto column = [&](double degrees) {
        return static_cast<std::int64_t>(std::clamp(std::floor((degrees / 360 + 0.5) * count), 0., count - 1));
    };
    const auto row = [&](double degrees) {
        /* the map ends there, and there would be no result at the poles */
        const double latitude = qDegreesToRadians(std::clamp(degrees, -85.06, 85.06));
        const double y = std::asinh(std::tan(latitude)) / (2 * M_PI);
        return static_cast<std::int64_t>(std::clamp(std::floor((0.5 - y) * count), 0., count - 1));
    };
    return {column(m_west), row(m_north), column(m_east), row(m_south)};
}

void PmtilesArchive::reportDamage(const TileAddress &tile, const char *problem) const {
    if (m_damage_reported.exchange(true)) return;
    qCCritical(lcMap).noquote() << "The map" << m_path << "is damaged, some parts are missing. Tile"
                                << QStringLiteral("%1/%2/%3:").arg(tile.zoom).arg(tile.x).arg(tile.y) << problem;
}

std::optional<PmtilesArchive::TileData> PmtilesArchive::readPart(
    qint64 offset, qint64 size, bool compressed, int max_size) const {
    if (size <= 0 || size > max_size) return std::nullopt;
    const int file_size = static_cast<int>(size);
    CachedFile::Data data = m_file->read(offset, file_size);
    if (!data) return std::nullopt;
    if (!compressed) return TileData(std::move(data), file_size);

    const std::span<const unsigned char> bytes(data.bytes(), static_cast<std::size_t>(file_size));
    const std::optional<int> begin = gzip_data_offset(bytes);
    if (!begin) return std::nullopt;
    const quint32 plain_size = qFromLittleEndian<quint32>(bytes.data() + file_size - 4);
    /* the best compression is 1032:1 */
    if (plain_size > static_cast<quint32>(max_size) || plain_size / 1032 > static_cast<quint32>(file_size))
        return std::nullopt;
    CachedFile::Data plain = m_file->read(
        offset + *begin, file_size - *begin - gzip_trailer_size, static_cast<int>(plain_size), CachedFile::deflate);
    if (!plain) return std::nullopt;
    return TileData(std::move(plain), static_cast<int>(plain_size));
}

PmtilesArchive::DirectoryPointer PmtilesArchive::readDirectory(qint64 offset, qint64 size) const {
    const std::optional<TileData> data = readPart(offset, size, m_directories_compressed, max_directory_size);
    if (!data) return nullptr;
    /* first the number of entries, and then one column after the other */
    ProtobufReader columns(data->bytes());
    const std::uint64_t count = columns.varint();
    /* each of the four columns needs at least a byte for an entry */
    if (columns.failed() || count > columns.left() / 4) return nullptr;
    auto ret = std::make_shared<Directory>(static_cast<std::size_t>(count));
    quint64 tile = 0;
    for (Entry &entry : *ret) {
        const quint64 step = columns.varint();
        if (step > UINT64_MAX - tile) return nullptr;
        entry.tile = tile += step;
    }
    const quint64 end = TileAddress::firstNumber(m_max_zoom + 1);
    for (std::size_t i = 0; i < ret->size(); i++) {
        Entry &entry = (*ret)[i];
        const quint64 run = columns.varint(), next = i + 1 < ret->size() ? (*ret)[i + 1].tile : end;
        /* the tiles of an entry must be before the ones of the next entry */
        if (entry.tile >= next || run > next - entry.tile) return nullptr;
        entry.run = static_cast<quint32>(run);
    }
    for (Entry &entry : *ret) {
        const quint64 entry_size = columns.varint();
        if (!entry_size || entry_size > INT_MAX) return nullptr;
        entry.size = static_cast<quint32>(entry_size);
    }
    const Entry *last = nullptr;
    for (Entry &entry : *ret) {
        const quint64 value = columns.varint();
        if (!value && !last) return nullptr;
        /* 0 is directly after the entry before */
        entry.offset = value ? value - 1 : last->offset + last->size;
        if (!(entry.run ? m_tiles : m_leaves).contains(entry.offset, entry.size)) return nullptr;
        last = &entry;
    }
    return columns.failed() ? nullptr : ret;
}

PmtilesArchive::DirectoryPointer PmtilesArchive::readLeaf(const Entry &entry) const {
    const auto use = [this](auto *cached) {
        DirectoryPointer ret = cached->value;
        m_directories.release(cached);
        return ret;
    };
    {
        std::lock_guard lock(m_mutex);
        if (auto *cached = m_directories.find(entry.offset)) return use(cached);
    }
    DirectoryPointer ret = readDirectory(m_leaves.offset + static_cast<qint64>(entry.offset), entry.size);
    if (!ret) return nullptr;
    std::lock_guard lock(m_mutex);
    return use(m_directories.insert(entry.offset, ret, ret->size() * sizeof(Entry)));
}

std::optional<std::uint64_t> PmtilesArchive::nextTile(
    const Directory &directory, std::uint64_t number, int level) const {
    const auto after = std::ranges::upper_bound(directory, number, {}, &Entry::tile);
    if (after != directory.begin()) {
        const Entry &entry = *std::prev(after);
        if (entry.run) {
            if (number - entry.tile < entry.run) return number;
        }
        else if (const DirectoryPointer leaf = level < max_levels ? readLeaf(entry) : nullptr) {
            if (const std::optional<std::uint64_t> ret = nextTile(*leaf, number, level + 1)) return ret;
        }
    }
    /* a directory begins with the tile that its entry has */
    return after == directory.end() ? std::nullopt : std::make_optional<std::uint64_t>(after->tile);
}

std::optional<PmtilesArchive::TileData> PmtilesArchive::read(const TileAddress &tile) const {
    const quint64 number = tile.number();
    DirectoryPointer directory = m_root;
    for (int level = 0; level < max_levels; level++) {
        const auto after = std::ranges::upper_bound(*directory, number, {}, &Entry::tile);
        if (after == directory->begin()) return std::nullopt;
        const Entry &entry = *std::prev(after);
        if (entry.run) {
            if (number - entry.tile >= entry.run) return std::nullopt;
            std::optional<TileData> ret = readPart(
                m_tiles.offset + static_cast<qint64>(entry.offset), entry.size, m_tiles_compressed, max_tile_size);
            if (!ret) reportDamage(tile, "it can't be read");
            return ret;
        }
        directory = readLeaf(entry);
        if (!directory) {
            reportDamage(tile, "its directory can't be read");
            return std::nullopt;
        }
    }
    reportDamage(tile, "the directories refer to each other");
    return std::nullopt;
}
