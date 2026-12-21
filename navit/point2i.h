#pragma once

#include <span>
#include <type_traits>
#include <vector>

#include "coord.h"
#include "point.h"

/**
 * @brief Integer 2D coordinate used for map vertices, layout vertices and screen points.
 *
 * Plain 8 byte value type, meant to be stored contiguously in `std::vector`/`QList` and passed by value.
 */
struct Point2i {
    int x = 0;
    int y = 0;

    friend constexpr bool operator==(const Point2i &, const Point2i &) = default;
};

static_assert(sizeof(Point2i) == 2 * sizeof(int));
static_assert(std::is_trivially_copyable_v<Point2i>);

/** A closed or open sequence of vertices. */
using PointList = std::vector<Point2i>;

/* Conversions from/to the legacy C structs */
constexpr Point2i to_point2i(const struct point &p) { return {p.x, p.y}; }
constexpr Point2i to_point2i(const struct coord &c) { return {c.x, c.y}; }
constexpr struct point to_point(Point2i p) { return {p.x, p.y}; }
constexpr struct coord to_coord(Point2i p) { return {p.x, p.y}; }
