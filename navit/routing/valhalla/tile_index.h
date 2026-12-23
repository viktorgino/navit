#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

/** @brief A part of the routing data, in the format of Valhalla */
struct RoutingTile {
    uint32_t id = 0; /**< The level in the lowest 3 bits, then the number in this level */
    std::span<const std::byte> data;
};

/** What is wrong with a file with routing data */
enum class TileIndexError {
    NoIndex,      /**< It doesn't begin with the list of its tiles, or isn't a tar file at all */
    TooManyTiles, /**< Or too large ones */
    DamagedIndex, /**< The list doesn't fit to the file */
    DamagedTile,  /**< A tile isn't the one of the list */
    OtherVersion, /**< The tiles are for another version of Valhalla */
    OtherDataset, /**< The tiles are from another build */
};

/** @brief The tiles of a file with routing data */
struct TileIndex {
    std::vector<RoutingTile> tiles;
    std::string version; /**< Of the Valhalla that made them */
    uint64_t dataset = 0;
    std::optional<TileIndexError> error; /**< The rest isn't complete then */
};

/**
 * @brief Find the tiles of a tar file, and check that they can be given to Valhalla
 *
 * Valhalla itself trusts the list of the tiles at the start of the file, and crashes if it is wrong. This doesn't check
 * what is inside of the tiles.
 *
 * @param file All of the file. The tiles are parts of it.
 * @param dataset The build that the tiles have to be from. They have to be from the same one if it is empty.
 */
TileIndex read_tile_index(std::span<const std::byte> file, std::optional<uint64_t> dataset);
