#pragma once

#include "tile_builder.h"

/**
 * @brief Get an arrow that points to the north, with a size of about one unit
 *
 * @param estimated Paler, because this is only where the vehicle probably is
 */
MeshData vehicle_marker(bool estimated = false);
