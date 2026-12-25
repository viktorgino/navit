#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

#include "core/map_driver.h"
#include "pmtiles_archive.h"
#include "vector_tile.h"

/**
 * @brief Reads the items of a map with vector tiles
 *
 * The level of detail is the zoom of the tiles, so that a unit of a tile is a bit smaller than a pixel. The tiles with
 * the highest zoom have everything, they are used if more detail is needed.
 */
class PmtilesReader : public ItemReader {
   public:
    PmtilesReader(MapId map, const PmtilesArchive &archive, const std::optional<MapSelection> &selection);

    /** @brief See MapDriver::hasTiles(). Can be called before the first item is read. */
    bool hasAllTiles() const;

    Step next() override;
    bool find(ItemId id) override;
    std::span<const Point2i> coords() override;
    bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override;
    std::optional<CoordRect> cutAt() const override;

   private:
    const PmtilesArchive &m_archive;
    std::optional<CoordRect> m_area;
    std::function<bool(std::uint64_t, const CoordRect &)> m_is_elsewhere; /**< See MapSelection */
    TileRange m_range;                                                    /**< The tiles to read */
    std::int64_t m_x = 0, m_y = 0;
    /** The next tile of a big range, which is read in the order of the file. Nothing for a small one. */
    std::optional<std::uint64_t> m_number;
    TileAddress m_address;
    std::size_t m_read = 0;           /**< The size of all tiles up to now */
    std::optional<VectorTile> m_tile; /**< The current one */
    std::size_t m_next = 0;           /**< Its next item */
    VectorTile::Box m_box;            /**< The part of it to read. Only used if there is an area. */
    int m_box_extent = 0;             /**< The box is for items with this extent, 0 if there is none yet */

    /* the current item */
    std::size_t m_index = 0;
    bool m_has_coords = false;
    PointList m_coords, m_hole;

    /** @return Whether there is another tile in the range. `Busy` if it has to be called again. */
    Step nextAddress();
    bool isElsewhere(const TileAddress &address) const;
    void setTile(const TileAddress &address);
    void setItem(std::size_t index);
    VectorTile::Box boxFor(int extent) const;
    void convert(std::span<const VectorTile::Point> points, PointList &result) const;
    Attribute toAttribute(const VectorTile::Property &property) const;
};
