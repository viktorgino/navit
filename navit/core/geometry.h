#pragma once

#include <optional>
#include <span>
#include <vector>

#include "core/coordinates.h"

/** Distance between two map coordinates in meters */
double map_distance(projection pro, Point2i a, Point2i b);

/** Length of a line in meters */
double polyline_length(projection pro, std::span<const Point2i> line);

/** Get the point in the middle of a line. Nothing if it is empty. */
std::optional<Point2i> line_middle(std::span<const Point2i> line);

/** Whether a point is inside of an area. Its last point is connected with the first one if they are different. */
bool is_inside(std::span<const Point2i> area, Point2i p);

/** Direction from one point to another in degrees, 0 is north and 90 is east */
int bearing(Point2i from, Point2i to);

/** Get the same angle in degrees between -180 and 180 */
int normalize_angle(int angle);

/** Direction in which a line begins, or in which it ends, like bearing(). 0 if it has no length. */
int bearing_at_begin(std::span<const Point2i> line);
int bearing_at_end(std::span<const Point2i> line);

/** Get the point (projection_mg) in a distance in meters and a direction in degrees */
Point2i point_in_direction(Point2i from, double distance, double direction);

/** Square of the distance in units of the map, INT_MAX if it doesn't fit */
int distance_squared(Point2i a, Point2i b);

/**
 * @brief Get the parts of a line that are inside of a rectangle
 *
 * What runs along a side of it was cut off there and isn't part of them, also if it is one unit beside it because of
 * rounding. But if something goes further than that side, it was cut somewhere behind it. Then a line along the side is
 * a real one. It is inside if it runs exactly along the right or the top side, but not at the left or the bottom one,
 * so that only one of two neighbours has it.
 *
 * If the line is closed, the place where it begins doesn't divide a part.
 *
 * @param bounds Around everything that was cut together with the line
 */
std::vector<PointList> parts_inside(std::span<const Point2i> line, const CoordRect &area, const CoordRect &bounds);

struct ClosestPoint {
    Point2i point;
    int distance_squared = 0;
    int segment = 0; /**< Index of the first point of the segment */
};

/**
 * @brief Get the point of a line that is closest to another point
 *
 * @return Nothing if all of the line is so far away that the square of the distance doesn't fit
 */
std::optional<ClosestPoint> closest_point(std::span<const Point2i> line, Point2i to);

/**
 * @brief Leave out points of a line (Ramer-Douglas-Peucker algorithm)
 *
 * @param tolerance_squared Square of the distance the result may have from the line
 */
PointList simplify_line(std::span<const Point2i> line, double tolerance_squared);
