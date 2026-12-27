#pragma once

#include <vector>

#include "core/item_type.h"
#include "core/lane_guidance.h"
#include "navit_core_export.h"

struct RouteLanes;
struct RouteManeuver;
struct RouteResult;

/** Whether a road is so unimportant that the arrows on the lanes often don't have it, like the way to a car park */
bool is_minor_road(ItemType type);

/** On which side of the road the driver has to be for a maneuver */
NAVIT_CORE_EXPORT NextLanes::Side side_of(const RouteManeuver &maneuver);

/**
 * @brief Find out which lanes the driver needs on a route
 *
 * Besides the maneuvers there are the junctions where the driver only goes on, but not on all lanes: "keep in the two
 * right lanes, the left one leaves". Nobody tells it there, and who sees it too late has to leave the road. So they are
 * part of it, but only if there is a lane that leads somewhere else, and each arrow has a road.
 *
 * Between lanes that are right, the ones that also suit the next junction are recommended if it follows within
 * Navigation::maxCombined. That is the distance up to which the driver is told both together.
 *
 * This is done only once for each route, and doesn't look at the map again.
 *
 * @param route Complete with its maneuvers, and the arrows in RouteResult::lanes
 * @return In the order of the way. Without the ones that don't fit the junction.
 */
NAVIT_CORE_EXPORT std::vector<RouteLanes> find_route_lanes(const RouteResult &route);
