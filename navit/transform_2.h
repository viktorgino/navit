#pragma once

#include <optional>
#include <span>
#include <vector>

#include "point2i.h"

extern "C" {
#include "coord.h"
#include "point.h"
#include "debug.h"
#include "transform.h"
}

/**
 * @brief Transform map coordinates to screen coordinates
 *
 * Coordinates behind the view plane are clipped, so in 3D mode the result can have less points than the input.
 *
 * @param t The transformation to apply
 * @param required_projection The projection of `coords`
 * @param coords Coordinates to transform
 * @param[out] result Receives the screen points. Cleared first, so the buffer can be reused between calls.
 * @param mindist Points closer than this (in pixels) to the previous one are skipped, 0 to keep all of them
 * @param width Line width to scale for each point
 * @param[out] width_result Receives the width at each point of `result`, can be NULL. Cleared first.
 */
void transform_point_buf(
    const transformation *t, projection required_projection, std::span<const Point2i> coords, PointList &result,
    int mindist, int width, std::vector<int> *width_result = nullptr);

/**
 * @brief Transform a single map coordinate to a screen point
 *
 * @return The screen point or nothing if the coordinate is behind the view plane
 */
std::optional<Point2i> transform_point(const transformation *t, projection required_projection, Point2i coord);
