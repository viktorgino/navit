#pragma once

#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include "core/lru_cache.h"
#include "core/map_driver.h"
#include "pmtiles_archive.h"
#include "vector_tile.h"

/**
 * @brief The tiles of a map that were decoded last
 *
 * On the highest zoom of the screen a tile of the map is needed again for thousands of tiles of the renderer. It can be
 * used by several threads. If they need the same tile at the same time it is only decoded by one of them.
 */
class VectorTileCache {
   public:
    using TilePointer = std::shared_ptr<const VectorTile>;

    explicit VectorTileCache(const PmtilesArchive &archive);

    /** @return `nullptr` if there is no such tile, or if it is damaged */
    TilePointer get(const TileAddress &address);

   private:
    /** A tile that a thread is reading */
    struct Loading {
        std::once_flag once;
        TilePointer tile;
    };

    const PmtilesArchive &m_archive;
    std::mutex m_mutex;
    LruCache<std::uint64_t, TilePointer> m_tiles;
    std::unordered_map<std::uint64_t, std::shared_ptr<Loading>> m_loading;

    TilePointer load(const TileAddress &address) const;
};

/** @brief Reads the items of a map with vector tiles */
class PmtilesReader : public ItemReader {
   public:
    PmtilesReader(const MapDriver *map, const PmtilesArchive &archive, VectorTileCache &cache)
        : ItemReader(map), m_archive(archive), m_cache(cache) {}

    /**
     * @brief Read the tiles of an area
     *
     * The level of detail is the zoom of the tiles, so that a unit of a tile is a bit smaller than a pixel. The tiles
     * with the highest zoom have everything, they are used if more detail is needed.
     */
    void start(const std::optional<MapSelection> &selection);

    Step next() override;
    bool find(ItemId id) override;
    std::span<const Point2i> coords() override;
    bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override;
    std::optional<CoordRect> cutAt() const override;

   private:
    const PmtilesArchive &m_archive;
    VectorTileCache &m_cache;
    std::optional<CoordRect> m_area;

    TileRange m_range; /**< The ones to read */
    std::int64_t m_x = 0, m_y = 0;
    /** The next tile of a big range, which is read in the order of the file. Nothing for a small one. */
    std::optional<std::uint64_t> m_number;
    TileAddress m_address;
    VectorTileCache::TilePointer m_tile; /**< The current one */
    VectorTile::Box m_box;               /**< The part of it to read. Only used if there is an area. */
    int m_box_extent = 0;                /**< The box is for items with this extent, 0 if there is none yet */
    std::size_t m_next = 0;

    /* the current item */
    std::size_t m_index = 0;
    bool m_has_coords = false;
    PointList m_coords, m_hole;

    /** @return Whether there is another tile in the range. `Busy` if it has to be called again. */
    Step nextAddress();
    void setBox(int extent);
    void setItem(std::size_t index);
    void convert(std::span<const VectorTile::Point> points, PointList &result) const;
    Attribute toAttribute(const VectorTile::Property &property) const;
};
