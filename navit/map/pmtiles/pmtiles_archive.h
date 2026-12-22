#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

#include <QString>

#include "core/cached_file.h"
#include "core/lru_cache.h"
#include "tile_address.h"

/** The tiles from the first to the last one, both belong to it */
struct TileRange {
    std::int64_t x0 = 0, y0 = 0, x1 = -1, y1 = -1;

    bool isEmpty() const { return x0 > x1 || y0 > y1; }
    std::int64_t count() const { return isEmpty() ? 0 : (x1 - x0 + 1) * (y1 - y0 + 1); }
    bool contains(const TileAddress &tile) const {
        return tile.x >= x0 && tile.x <= x1 && tile.y >= y0 && tile.y <= y1;
    }
    TileRange intersected(const TileRange &other) const;
};

/**
 * @brief The file of a map with vector tiles: a PMTiles archive of version 3
 *
 * See https://github.com/protomaps/PMTiles/blob/main/spec/v3/spec.md. The file begins with a header. The root directory
 * says where the tiles are, or where the directories for a part of them are. Only the parts that are needed are read,
 * so that the file can be as big as a continent.
 *
 * Several threads can read tiles at the same time. Everything that is read from the file is checked, a tile that is
 * damaged is left out.
 */
class PmtilesArchive {
   public:
    /** @brief The content of a tile, it must not exist longer than the archive */
    class TileData {
       public:
        TileData(CachedFile::Data data, int size) : m_data(std::move(data)), m_size(size) {}
        std::span<const unsigned char> bytes() const { return {m_data.bytes(), static_cast<std::size_t>(m_size)}; }

       private:
        CachedFile::Data m_data;
        int m_size;
    };

    /** @param[out] error Why the file can't be used */
    static std::unique_ptr<PmtilesArchive> open(const QString &path, QString &error);

    /**
     * @brief Choose the tiles for a level of detail
     *
     * A map doesn't need tiles for each zoom, that would make it a lot bigger.
     *
     * @return The next zoom that has tiles, the highest one if there is none
     */
    int zoomFor(int order) const;
    /** The tiles of the area that the map is made for */
    TileRange tiles(int zoom) const;

    /** @return Nothing if there is no such tile, or if it is damaged. This is logged once. */
    std::optional<TileData> read(const TileAddress &tile) const;

    /**
     * @brief Find the tiles that exist, without looking for each tile of an area
     *
     * @return The first number of a tile that isn't below `number`, nothing if there are no more
     */
    std::optional<std::uint64_t> nextTile(std::uint64_t number) const { return nextTile(*m_root, number, 0); }

    /** @brief Log that a tile is damaged, but not for each one: a map is read again and again */
    void reportDamage(const TileAddress &tile, const char *problem) const;

   private:
    struct Section {
        qint64 offset = 0;
        qint64 size = 0;

        bool contains(quint64 offset, quint64 size) const;
    };
    /** Where the tiles from a number on are. If there is no #run it is the place of another directory. */
    struct Entry {
        quint64 tile = 0;
        quint64 offset = 0;
        quint32 size = 0;
        quint32 run = 0; /**< How many tiles have the same content */
    };
    using Directory = std::vector<Entry>;
    using DirectoryPointer = std::shared_ptr<const Directory>;

    QString m_path;
    std::unique_ptr<CachedFile> m_file;
    Section m_leaves; /**< The directories that the root refers to */
    Section m_tiles;
    bool m_directories_compressed = false;
    bool m_tiles_compressed = false;
    int m_max_zoom = 0;
    std::vector<int> m_zooms;                                /**< The ones that have tiles, there is at least one */
    double m_west = 0, m_south = 0, m_east = 0, m_north = 0; /**< In degrees */
    DirectoryPointer m_root;
    mutable std::mutex m_mutex; /**< Protects #m_directories */
    mutable LruCache<quint64, DirectoryPointer> m_directories;
    mutable std::atomic<bool> m_damage_reported = false;

    explicit PmtilesArchive(const QString &path);

    /** @return Why the file can't be used, empty if it can */
    QString readHeader();
    std::optional<TileData> readPart(qint64 offset, qint64 size, bool compressed, int max_size) const;
    /** @return `nullptr` if it is damaged */
    DirectoryPointer readDirectory(qint64 offset, qint64 size) const;
    DirectoryPointer readLeaf(const Entry &entry) const;
    std::optional<std::uint64_t> nextTile(const Directory &directory, std::uint64_t number, int level) const;
};
