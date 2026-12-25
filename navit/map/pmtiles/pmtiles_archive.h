#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include <QString>

#include "core/cached_file.h"
#include "tile_address.h"
#include "vector_tile.h"

/**
 * @brief The file of a map with vector tiles: a PMTiles archive of version 3
 *
 * See https://github.com/protomaps/PMTiles/blob/main/spec/v3/spec.md. The file begins with a header. The root directory
 * says where the tiles are, or where the directories for a part of them are. Only the parts that are needed are read,
 * so that the file can be as big as a continent. Directories and decoded tiles are kept in the cache of the files.
 *
 * Several threads can read tiles at the same time. Everything that is read from the file is checked, what is damaged is
 * left out.
 */
class PmtilesArchive {
   public:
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

    /** @return Nothing if there is no such tile, or if it can't be read */
    std::optional<VectorTile> read(const TileAddress &tile) const;

    /**
     * @brief Find the tiles that exist, without looking for each tile of an area
     *
     * @return The first number of a tile that isn't below `number`, nothing if there are no more
     */
    std::optional<std::uint64_t> nextTile(std::uint64_t number) const { return nextTile(m_root, number, 0); }

    /** @brief The numbers of the tiles that read() couldn't read, or only a part of them. Nobody knows the other ones
     * that are damaged. */
    std::vector<std::uint64_t> damagedTiles() const;

    /** @brief Log why something can't be shown, but only once for each file: a map is read again and again */
    void report(const QString &problem) const;

   private:
    /** A part of the file */
    struct Section {
        quint64 offset = 0;
        quint64 size = 0;

        bool contains(quint64 part_offset, quint64 part_size) const {
            return part_offset <= size && part_size <= size - part_offset;
        }
    };
    /** Where the tiles from a number on are. If there is no #run it is the place of another directory. */
    struct Entry {
        quint64 tile = 0;
        quint64 offset = 0;
        quint32 size = 0;
        quint32 run = 0; /**< How many tiles have the same content */
    };
    /** Entries that are sorted by their tiles, must not exist longer than the archive */
    using Directory = CachedFile::Data;

    QString m_path;
    std::unique_ptr<CachedFile> m_file;
    Section m_leaves; /**< The directories that the root refers to */
    Section m_tiles;
    bool m_directories_compressed = false;
    bool m_tiles_compressed = false;
    int m_max_zoom = 0;
    std::vector<int> m_zooms; /**< The ones that have tiles, there is at least one */
    Directory m_root;
    mutable std::atomic<bool> m_reported = false;
    mutable std::mutex m_damaged_mutex;
    mutable std::set<std::uint64_t> m_damaged; /**< See damagedTiles() */
    mutable std::atomic<bool> m_has_damaged = false;

    PmtilesArchive(const QString &path, std::unique_ptr<CachedFile> file) : m_path(path), m_file(std::move(file)) {}

    /** @return Why the file can't be used, empty if it can */
    QString readHeader();

    void addDamaged(std::uint64_t number) const;

    static std::span<const Entry> entries(const Directory &directory);
    /** @return The entry that can have a tile, `nullptr` if there is none */
    static const Entry *entryFor(const Directory &directory, std::uint64_t number);
    /** @return Has no entries if it is damaged */
    Directory readDirectory(quint64 offset, quint64 size) const;
    CachedFile::Made decodeDirectory(std::span<const unsigned char> part) const;
    Directory readLeaf(const Entry &entry) const;
    std::optional<std::uint64_t> nextTile(const Directory &directory, std::uint64_t number, int level) const;
};
