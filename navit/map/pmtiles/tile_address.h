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
