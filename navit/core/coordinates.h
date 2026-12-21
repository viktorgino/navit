#pragma once

#include <optional>
#include <string_view>

#include <QPointF>
#include <QString>

#include "core/geo_coord.h"
#include "point2i.h"

extern "C" {
#include "coord.h"
#include "projection.h"
}

/** Radius of the sphere used by projection_mg in meters */
inline constexpr double earth_radius = 6371000.0;

/**
 * @brief A coordinate on the map together with its projection
 */
struct MapCoord {
    Point2i point;
    projection pro = projection_mg;

    bool operator==(const MapCoord &) const = default;
};

/**
 * @brief An area of the map or the screen, the borders belong to it
 *
 * On the map y grows to the north, so that `bottom` is the southern border. On the screen it is the upper one.
 */
struct CoordRect {
    int left = 0;
    int bottom = 0;
    int right = -1;
    int top = -1;

    static constexpr CoordRect at(Point2i p) { return {p.x, p.y, p.x, p.y}; }
    static constexpr CoordRect fromMap(const struct coord_rect &r) { return {r.lu.x, r.rl.y, r.rl.x, r.lu.y}; }
    constexpr struct coord_rect toMap() const { return {{left, top}, {right, bottom}}; }

    bool operator==(const CoordRect &) const = default;

    constexpr int width() const { return right - left; }
    constexpr int height() const { return top - bottom; }
    /** An empty rectangle doesn't contain or intersect anything */
    constexpr bool isEmpty() const { return left > right || bottom > top; }
    constexpr bool contains(Point2i p) const { return p.x >= left && p.x <= right && p.y >= bottom && p.y <= top; }
    constexpr bool intersects(const CoordRect &other) const {
        return !isEmpty() && !other.isEmpty() && left <= other.right && right >= other.left && bottom <= other.top &&
               top >= other.bottom;
    }
    /** Make it big enough for a point */
    void extend(Point2i p);
};

/* Mercator projection with the full precision */
QPointF mercator_from_geo(const GeoCoord &geo);
GeoCoord geo_from_mercator(QPointF mercator);
/** Mercator units per meter at a map coordinate */
double mercator_scale(double y);

/** Convert UTM coordinates in meters. On the southern hemisphere the northing is relative to 10000 km south. */
GeoCoord geo_from_utm(double easting, double northing, int zone, bool northern);

/** @return A coordinate at 0/0 if there is no conversion for the projection */
GeoCoord to_geo(projection pro, Point2i c);
/** @return The closest coordinate, nothing if there is no conversion for the projection */
std::optional<Point2i> from_geo(projection pro, const GeoCoord &geo);
/** Convert a coordinate from one projection to another. The target has to be supported by from_geo(). */
Point2i convert_projection(Point2i c, projection from, projection to);

/** @brief Get the smallest area that has the corners of an area of another projection */
CoordRect convert_area(const CoordRect &area, projection from, projection to);

/** @return `nullptr` for a projection without a name */
const char *projection_name(projection pro);

/**
 * @brief Get a projection by its name
 *
 * Besides the names of the projections this can be a part of the UTM grid, upper and lower case letters are the same:
 *  - `utm32n` or `utm32s`: a zone with its hemisphere
 *  - `utm32u`: a zone with its latitude band. The bands N and S can't be used, see above.
 *  - `utmref32uqc`: a zone, a latitude band and a square of 100 km
 *
 * @return The projection and the offset to add to the coordinates
 */
std::optional<MapCoord> projection_from_text(std::string_view name);

/** @brief Result of parse_coordinate() */
struct ParsedCoordinate {
    GeoCoord geo;
    std::optional<MapCoord> map; /**< Set if the text had a map coordinate, which is more precise than #geo then */
    int length = 0;              /**< Number of characters that belong to the coordinate */

    /** The coordinate for a projection that is supported by from_geo() */
    Point2i toMap(projection pro) const;
};

/**
 * @brief Read a coordinate at the beginning of a text
 *
 * The text may start with a projection and a colon. These formats are supported:
 *  - `[projection:][-]0x1234 [-]0x1234`: map coordinate, the default projection is `mg`
 *  - `[geo:]5230.5 N 01324.25 E`: latitude and longitude, degrees and minutes as DDMM.mm
 *  - `utm32n:500000 5500000`: UTM coordinate in meters, see projection_from_text()
 *  - `13.404 52.52`: longitude and latitude in degrees
 *  - `52.52,13.404`: latitude and longitude in degrees, only if there is no space in the text
 *
 * @return Nothing if the text doesn't start with a valid coordinate
 */
std::optional<ParsedCoordinate> parse_coordinate(std::string_view text);

/** Format a latitude for people, e.g. `52°30'5"N` */
QString format_latitude(double degrees, coord_format format);
/** Format a longitude for people, e.g. `13°24'15"E` */
QString format_longitude(double degrees, coord_format format);
