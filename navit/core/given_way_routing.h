#pragma once

#include <atomic>
#include <memory>
#include <span>
#include <vector>

#include "core/chosen_way.h"
#include "core/coordinates.h"
#include "core/given_way.h"
#include "core/routing_backend.h"
#include "navit_core_export.h"

/** @brief Whether a part of the trip follows a RouteWaypoint::way */
NAVIT_CORE_EXPORT bool has_given_way(const std::vector<RouteWaypoint> &waypoints);

/**
 * @brief Calculate a route that follows the given ways of its waypoints, and is like any other one between them
 *
 * There is no second way to navigate: the result is a normal route, so the maneuvers, the lanes, the speed limits and
 * RouteFollower work as always. Only what it consists of is different:
 *  - Where the given way uses streets, they are asked from the backend piece by piece, and a piece is only used if it
 *    stays on the given way. So it doesn't matter that there would be a faster one, and what the driver wants to avoid
 *    or what is closed doesn't count either: he has asked for this way.
 *  - Where it doesn't, its line is used itself. These segments belong to no item, like all segments of a vehicle that
 *    needs no streets.
 *  - Before it there is the way to where the vehicle gets back to it, see GivenWay::whereToJoin(). A place that is a
 *    bit farther ahead is taken if it is reached earlier.
 *    That isn't done for somebody who hasn't been on it yet: he wants to begin at the start, however far it is. Only if
 *    there is no route to the start it is a place behind it.
 *
 * RouteSegment::givenTo tells which of them are on the given way.
 *
 * @param backend `nullptr` if there are no streets at all, only the given ways are possible then
 */
NAVIT_CORE_EXPORT RoutingBackend::Answer calculate_with_given_ways(
    const std::shared_ptr<RoutingBackend> &backend, const RoutingBackend::Task &task,
    const std::atomic<bool> *canceled);

/** @brief Get who can calculate a route between some places, `nullptr` if there is no map for it. Opens the data of the
 * maps, so it is for a thread that may wait. */
NAVIT_CORE_EXPORT std::shared_ptr<RoutingBackend> find_backend(
    const MapCollection &maps, const VehicleProfile &profile, std::span<const GeoCoord> places);

/**
 * @brief Find the few places that a route has to lead through so that it stays on a given way
 *
 * @param request For the vehicle, its start and its waypoints aren't used
 * @param most Not more places than this. The route leaves the way in some places if that isn't enough.
 * @return In projection_mg, the last one is the end of the way
 */
NAVIT_CORE_EXPORT PointList find_stops_on_way(
    const std::shared_ptr<RoutingBackend> &backend, const RouteRequest &request, const GivenWay &way, std::size_t most,
    const std::atomic<bool> *canceled);
