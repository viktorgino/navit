#pragma once

#include <functional>
#include <vector>

#include "map_camera.h"
#include "tile_key.h"

/**
 * @brief Get the tiles that are needed to show the ground, the most important ones first
 *
 * Tiles that are further away have less details. The tiles don't overlap.
 */
std::vector<TileKey> select_tiles(const MapCamera &camera);

/**
 * @brief Get the tiles to show while some of the wanted ones aren't available yet
 *
 * Uses tiles with more or less details instead. The returned tiles don't overlap.
 */
std::vector<TileKey> replace_missing_tiles(
    const std::vector<TileKey> &wanted, const std::function<bool(const TileKey &)> &available);
