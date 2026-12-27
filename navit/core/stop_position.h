#pragma once

#include <optional>
#include <span>

#include "core/coordinates.h"
#include "core/route_plan.h"
#include "core/router.h"

/**
 * @brief Find the position of a new stop among the destinations of the route that needs the shortest detour
 *
 * The detour is estimated with the straight lines between the places. This reads no map, so it can be done by any
 * thread and the result is there at once. The way on the streets would need a new route for each position. The estimate
 * can be wrong if there is something between the places that has to be driven around, like a river. That's why the user
 * can choose another position.
 *
 * The stop is on the way to the destination, so it is never the last one if there is a destination.
 *
 * @param start Where the vehicle is, nothing if it isn't known
 * @param destinations The next one is the first
 * @return The index of the new stop, 0 to visit it first
 */
int best_stop_position(
    const std::optional<GeoCoord> &start, std::span<const RouteWaypoint> destinations, const MapCoord &stop);

/**
 * @brief The same with the streets of the current route, for a stop that is close to it
 *
 * It is right where the straight lines aren't: on the way around a bay, or if the route passes a place twice.
 *
 * @return Nothing if the stop is too far away from the route, see RouteCorridor::kWidth
 */
std::optional<int> best_stop_position(const RoutePlan &plan, const MapCoord &stop);
