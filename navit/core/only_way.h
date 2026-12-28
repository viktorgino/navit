#pragma once

#include <cstdint>
#include <vector>

#include "core/item_type.h"
#include "core/route.h"
#include "navit_core_export.h"
#include "point2i.h"

class Map;
class Router;
class Tracking;
struct VehicleProfile;

/**
 * @brief The way from a position on which there is nothing to decide: along the route, or up to the next junction
 */
struct OnlyWay {
    struct Street {
        ItemRef item;
        int direction = 1; /**< The one of the vehicle: 1 like the item, -1 against it */
        int flags = 0;     /**< AF_* */
        PointList line;    /**< In projection_mg and in the direction of the vehicle, at least two points */
        int limit = -1;    /**< In km/h, -1 if it isn't known. Only what streets_after() has found has it. */
    };
    /** Each one begins where the last one ends, and the first one at the position */
    std::vector<Street> streets;
    uint64_t route = 0; /**< The RouteResult::number at that time, also if the way isn't on this route */
};

/**
 * @brief Get the rest of a route up to the next waypoint, as far as it can be needed for a tunnel
 *
 * @param reach In meters, a tunnel that begins later isn't of interest
 * @param rest In meters, how much of the way behind the tunnel is wanted
 * @return It is empty if the vehicle has to turn around
 */
NAVIT_CORE_EXPORT OnlyWay only_way(const RouteResult &route, const RouteProgress &progress, double reach, double rest);

/**
 * @brief Read the streets into which the vehicle could drive at the end of another one
 *
 * @return Without the way back, but with the one-way streets that only lead to there. The caller has to look at
 * VehicleProfile::allows().
 */
NAVIT_CORE_EXPORT std::vector<OnlyWay::Street> streets_after(
    const Map &map, const VehicleProfile &profile, const OnlyWay::Street &last);

/** @brief Whether the vehicle follows the current route. A position that is a bit beside it is on it, too, it can be
 * wrong just before a tunnel. */
NAVIT_CORE_EXPORT bool is_on_route(const Router *router, const Tracking &tracking);

/** @brief Get the way ahead for TunnelDrive: the one of the route if the vehicle follows it, otherwise its street. That
 * is read from the map. */
NAVIT_CORE_EXPORT OnlyWay only_way(const Router *router, const Tracking &tracking);
