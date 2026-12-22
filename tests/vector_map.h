#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <zlib.h>

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QtEndian>

#include "map/pmtiles/tile_address.h"
#include "point2i.h"

/** @brief Writes small maps with vector tiles for the tests, see PmtilesArchive for how they are read */
namespace VectorMap {

inline void addVarint(QByteArray &data, std::uint64_t value) {
    for (; value >= 0x80; value >>= 7) data += static_cast<char>(value | 0x80);
    data += static_cast<char>(value);
}

inline void addBytes(QByteArray &data, int field, const QByteArray &bytes) {
    addVarint(data, field << 3 | 2);
    addVarint(data, bytes.size());
    data += bytes;
}

inline void addNumber(QByteArray &data, int field, std::uint64_t value) {
    addVarint(data, field << 3);
    addVarint(data, value);
}

enum class Kind { Points = 1, Lines = 2, Areas = 3 };
using Value = std::variant<const char *, double, bool, std::int64_t>;

struct Feature {
    Kind kind = Kind::Points;
    std::vector<std::pair<const char *, Value>> attributes;
    /** Points, lines or rings. Rings aren't closed: the first ring is clockwise on the screen, holes are not. */
    std::vector<PointList> parts;
    QByteArray encoded; /**< The commands of the geometry, instead of the parts */
};

inline QByteArray geometry(const Feature &feature) {
    if (!feature.encoded.isEmpty()) return feature.encoded;
    QByteArray ret;
    Point2i last;
    const auto add = [&](Point2i p) {
        for (const int delta : {p.x - last.x, p.y - last.y})
            addVarint(ret, static_cast<std::uint32_t>(delta) << 1 ^ static_cast<std::uint32_t>(delta >> 31));
        last = p;
    };
    for (const PointList &part : feature.parts) {
        addVarint(ret, 1 << 3 | 1);
        add(part.front());
        if (part.size() > 1) addVarint(ret, (part.size() - 1) << 3 | 2);
        for (std::size_t i = 1; i < part.size(); i++) add(part[i]);
        if (feature.kind == Kind::Areas) addVarint(ret, 1 << 3 | 7);
    }
    return ret;
}

inline QByteArray encodeValue(const Value &value) {
    QByteArray ret;
    if (const auto *text = std::get_if<const char *>(&value)) addBytes(ret, 1, *text);
    if (const auto *yes = std::get_if<bool>(&value)) addNumber(ret, 7, *yes);
    if (const auto *integer = std::get_if<std::int64_t>(&value))
        addNumber(ret, 6, static_cast<std::uint64_t>(*integer) << 1 ^ static_cast<std::uint64_t>(*integer >> 63));
    if (const auto *number = std::get_if<double>(&value)) {
        ret += static_cast<char>(3 << 3 | 1);
        const quint64 bits = qToLittleEndian(std::bit_cast<quint64>(*number));
        ret.append(reinterpret_cast<const char *>(&bits), sizeof(bits));
    }
    return ret;
}

/** A layer with these features. A tile can have several of them, they are just added to each other. */
inline QByteArray layer(const std::vector<Feature> &features, int extent = 4096) {
    QByteArray ret, keys, values;
    int count = 0;
    addNumber(ret, 15, 2);
    addBytes(ret, 1, "test");
    for (const Feature &feature : features) {
        QByteArray tags, data;
        for (const auto &[key, value] : feature.attributes) {
            addBytes(keys, 3, key);
            addBytes(values, 4, encodeValue(value));
            addVarint(tags, count);
            addVarint(tags, count++);
        }
        addBytes(data, 2, tags);
        addNumber(data, 3, static_cast<int>(feature.kind));
        addBytes(data, 4, geometry(feature));
        addBytes(ret, 2, data);
    }
    ret += keys + values;
    addNumber(ret, 5, extent);
    QByteArray tile;
    addBytes(tile, 3, ret);
    return tile;
}

inline QByteArray gzip(const QByteArray &data) {
    QByteArray ret(static_cast<qsizetype>(compressBound(data.size()) + 32), '\0');
    z_stream stream{};
    deflateInit2(&stream, 9, Z_DEFLATED, MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY);
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.data()));
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = reinterpret_cast<Bytef *>(ret.data());
    stream.avail_out = static_cast<uInt>(ret.size());
    deflate(&stream, Z_FINISH);
    ret.resize(static_cast<qsizetype>(stream.total_out));
    deflateEnd(&stream);
    return ret;
}

/** A PMTiles archive */
struct Archive {
    std::map<std::uint64_t, QByteArray> tiles; /**< By TileAddress::number() */
    int min_zoom = 14, max_zoom = 14;
    double west = -180, south = -85, east = 180, north = 85;
    int leaf_size = 0; /**< How many tiles have their own directory, 0 if there is only the one of the archive */

    QByteArray &tile(const TileAddress &address) { return tiles[address.number()]; }

    QByteArray data() const {
        QByteArray contents;
        std::vector<Entry> entries;
        for (const auto &[number, tile] : tiles) {
            const QByteArray compressed = gzip(tile);
            entries.push_back({number, contents.size(), compressed.size(), 1});
            contents += compressed;
        }
        QByteArray leaves;
        std::vector<Entry> root;
        if (leaf_size) {
            for (std::size_t i = 0; i < entries.size(); i += leaf_size) {
                const std::size_t end = std::min(entries.size(), i + leaf_size);
                const QByteArray leaf = directory({entries.begin() + i, entries.begin() + end});
                root.push_back({entries[i].tile, leaves.size(), leaf.size(), 0});
                leaves += leaf;
            }
        }
        const QByteArray first = directory(leaf_size ? root : entries), metadata = gzip("{}");

        QByteArray ret("PMTiles\3", 8);
        qint64 offset = 127;
        const auto number = [&](auto value) {
            value = qToLittleEndian(value);
            ret.append(reinterpret_cast<const char *>(&value), sizeof(value));
        };
        for (const QByteArray *part : {&first, &metadata, &std::as_const(leaves), &std::as_const(contents)}) {
            number(offset);
            number(static_cast<qint64>(part->size()));
            offset += part->size();
        }
        for (int i = 0; i < 3; i++) number(static_cast<qint64>(tiles.size()));
        ret += '\1';     /* sorted by the number of the tiles */
        ret += "\2\2\1"; /* gzip, gzip, vector tiles */
        ret += static_cast<char>(min_zoom);
        ret += static_cast<char>(max_zoom);
        for (const double degrees : {west, south, east, north}) number(static_cast<qint32>(degrees * 1e7));
        ret += static_cast<char>(min_zoom);
        number(qint32(0));
        number(qint32(0));
        return ret + first + metadata + leaves + contents;
    }

    bool write(const QString &path) const { return writeFile(path, data()); }
    static bool writeFile(const QString &path, const QByteArray &data) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    }

   private:
    struct Entry {
        std::uint64_t tile;
        qint64 offset, size;
        int run;
    };
    static QByteArray directory(const std::vector<Entry> &entries) {
        QByteArray ret;
        addVarint(ret, entries.size());
        std::uint64_t last = 0;
        for (const Entry &entry : entries) addVarint(ret, entry.tile - std::exchange(last, entry.tile));
        for (const Entry &entry : entries) addVarint(ret, entry.run);
        for (const Entry &entry : entries) addVarint(ret, entry.size);
        for (const Entry &entry : entries) addVarint(ret, entry.offset + 1);
        return gzip(ret);
    }
};

}  // namespace VectorMap
