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
 * @brief Get the tiles that come into view next if the camera keeps moving
 *
 * They can be built before they are needed. Otherwise there is something else or nothing at the edge of the view for a
 * moment, each time a tile is reached.
 *
 * @param velocity Of the center of the camera, in units per second
 * @param wanted The tiles that are in view now, see select_tiles(). They aren't returned.
 */
std::vector<TileKey> select_tiles_ahead(const MapCamera &camera, QPointF velocity, const std::vector<TileKey> &wanted);

/**
 * @brief Get the tiles to show while some of the wanted ones aren't available yet
 *
 * All wanted tiles that are available are shown. A missing one is replaced by the tiles with more details that cover
 * it. If they don't cover all of it, the closest tile with less details is shown as well. That one also covers wanted
 * tiles next to the missing one, so the returned tiles can overlap: the one with the higher level of detail has to be
 * drawn on top. They are sorted by their level of detail, the lowest one first.
 */
std::vector<TileKey> replace_missing_tiles(
    const std::vector<TileKey> &wanted, const std::function<bool(const TileKey &)> &available);
