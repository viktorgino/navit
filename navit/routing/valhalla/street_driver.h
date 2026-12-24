#pragma once

#include "core/map_driver.h"
#include "street_tiles.h"

/**
 * @brief The roads of the routing data as a map, for the position of the vehicle and for traffic
 *
 * Its items have the numbers of the edges of Valhalla, but only of the ones along the direction of their street. So
 * they are only valid as long as this is open, like the items of all other maps. StreetTiles::streetOf() tells the
 * street and the direction for any edge, for example of a route.
 */
class StreetDriver : public MapDriver {
   public:
    /**
     * @param tiles What read_tile_index() has found, the data has to exist as long as this
     * @throws std::runtime_error if a tile is damaged, see StreetTiles
     */
    explicit StreetDriver(std::span<const RoutingTile> tiles) : m_tiles(tiles) {}

    const StreetTiles &tiles() const { return m_tiles; }
    static ItemId idOf(std::uint64_t street) {
        return {static_cast<int>(street >> 32), static_cast<int>(static_cast<std::uint32_t>(street))};
    }

    static std::uint64_t streetOf(ItemId id) {
        return static_cast<std::uint64_t>(static_cast<std::uint32_t>(id.hi)) << 32 | static_cast<std::uint32_t>(id.lo);
    }

    /** Not for our own router: it would need the details of the junctions, and Valhalla is there for that */
    bool supports(MapUse use) const override { return use == MapUse::Streets; }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override;

   private:
    const StreetTiles m_tiles;
};
