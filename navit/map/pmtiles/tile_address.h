#pragma once

#include <cstdint>
#include <optional>

/**
 * @brief The place of a tile in the grid of web maps
 *
 * The world is one tile at zoom 0, and each tile has four children. x grows to the east and y to the south.
 */
struct TileAddress {
    static constexpr int max_zoom = 15; /**< The number of a tile at a higher zoom doesn't fit into an ItemId */

    int zoom = 0;
    std::uint32_t x = 0;
    std::uint32_t y = 0;

    bool operator==(const TileAddress &) const = default;

    /** @return Its number in a PMTiles archive: along a Hilbert curve, after all tiles with a lower zoom */
    std::uint64_t number() const;
    /** @return The number of the first tile with a zoom */
    static std::uint64_t firstNumber(int zoom);
    /** @return Nothing if the zoom would be more than #max_zoom */
    static std::optional<TileAddress> fromNumber(std::uint64_t number);
};

/** The tiles from the first to the last one, both belong to it */
struct TileRange {
    std::int64_t x0 = 0, y0 = 0, x1 = -1, y1 = -1;

    bool isEmpty() const { return x0 > x1 || y0 > y1; }
    std::int64_t count() const { return isEmpty() ? 0 : (x1 - x0 + 1) * (y1 - y0 + 1); }
    bool contains(const TileAddress &tile) const {
        return tile.x >= x0 && tile.x <= x1 && tile.y >= y0 && tile.y <= y1;
    }
    TileRange intersected(const TileRange &other) const;
    /**
     * @brief Go on after a tile that isn't in the range
     *
     * The steps are bigger the further away the range is. That's how few of them are needed, however many tiles a map
     * has.
     *
     * @return The number of a later tile, all tiles before it are outside. It can be the first one of the next zoom.
     */
    std::uint64_t skip(const TileAddress &tile) const;
};
