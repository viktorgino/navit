#pragma once

#include <optional>
#include <span>

#include "core/route.h"
#include "navit_core_export.h"
#include "point2i.h"

struct RouteState;
struct TrackingUpdate;

/**
 * @brief The way that the vehicle takes if it goes on like this
 */
struct WayAhead {
    /** In projection_mg, not longer than #max_distance. The position of the vehicle isn't part of it. If that is beside
     * the route because it wasn't matched to a street, the line is moved there. */
    PointList line;
    /** Where the vehicle is on the route. The line belongs to the route then, and only ends before #max_distance at the
     * last destination. Nothing if the vehicle isn't on the route. */
    std::optional<RouteProgress> progress;
    /** How far the position of the vehicle is before the one of #progress along the route, in meters. The progress
     * doesn't go back if a position is a bit behind the last one. */
    double lead = 0;

    /** In meters. This is enough for some seconds, and is all that has to be read for a position on a long route. */
    static constexpr double max_distance = 300;
};

/**
 * @brief Find the way ahead: the route if the vehicle follows it, otherwise the street where it is
 *
 * The street ends at the next crossing in most cases. It isn't known where the vehicle goes then.
 *
 * @param position In projection_mg
 * @param direction Where the vehicle drives to in degrees
 * @param speed In km/h
 * @param route `nullptr` if there is none
 * @param tracking What has matched the position to a street, `nullptr` if it isn't used
 * @param street The coordinates of this street, see Tracking::currentStreetCoords()
 * @return The line is empty if nothing is known about the way
 */
NAVIT_CORE_EXPORT WayAhead find_way_ahead(
    Point2i position, double direction, double speed, const RouteState *route, const TrackingUpdate *tracking,
    std::span<const Point2i> street);
