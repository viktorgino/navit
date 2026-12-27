#pragma once

#include <atomic>
#include <optional>

#include "core/coordinates.h"
#include "core/route_corridor.h"
#include "core/route_plan.h"
#include "navit_core_export.h"

/** @brief How a stop beside the route would change the trip, without the time at the stop */
struct StopDetour {
    bool isReachable = false; /**< `false` if there is no way to the place, or none back. The rest is 0 then. */
    int seconds = 0;          /**< How much later the vehicle is at the destination, never less than 0 */
    int meters = 0;           /**< How much longer the way is, can be negative */
    int arrival = 0;          /**< When the vehicle is at the stop, in seconds from now */
    int leave = 0;            /**< Where the way to it leaves the route, from the start of the route in meters */
    /** From the end of the way to the place, in meters. A mountain can be some kilometers away from the next street,
     * and a driver can still want to go there. For a petrol station there is something wrong then. */
    int missing = 0;

    bool operator==(const StopDetour &) const = default;
};

/** @brief A detour with the way there and back */
struct DetourRoute {
    StopDetour detour;
    RouteResult route = {}; /**< Only the part that begins and ends on the route of the trip */
};

/** @brief Where a place would be a stop of the current trip */
struct StopOnRoute {
    int position = 0; /**< Index among the destinations that are left */
    /** The way to it, from the start of the route in meters. Roughly. Nothing if the vehicle has to turn around. */
    std::optional<double> distance = {};
    double rough_seconds = 0;              /**< See RouteCorridor::Spot::detour */
    std::optional<StopDetour> detour = {}; /**< As soon as it was calculated */
};

/**
 * @brief Calculate the detour to a place with the same data and options as the route
 *
 * It isn't necessary to calculate the whole trip again. Only a part of it changes: from some kilometers before the
 * place to some kilometers behind it. If the way to the place leaves the route right at the beginning of this part, or
 * if the way back only meets it at its end, a longer part is calculated.
 *
 * If the driver has chosen the route, the detour is for this way: the route with the stop stays on it, too.
 *
 * This takes some milliseconds with routing data. With the streets of other maps it is some hundred, so not every place
 * of a long list can be calculated then.
 *
 * @param place In the projection of the route
 * @param spot Where the place is, from RouteCorridor::find()
 * @return Nothing if it was canceled
 */
NAVIT_CORE_EXPORT std::optional<StopDetour> calculate_detour(
    const RoutePlan &plan, const RouteCorridor &corridor, Point2i place, const RouteCorridor::Spot &spot,
    const std::atomic<bool> *canceled);
/** @brief The same with the streets that it uses */
std::optional<DetourRoute> find_detour(
    const RoutePlan &plan, const RouteCorridor &corridor, Point2i place, const RouteCorridor::Spot &spot,
    const std::atomic<bool> *canceled);
