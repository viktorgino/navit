#pragma once

#include <memory>

#include "core/route.h"
#include "core/routing_backend.h"

/**
 * @brief The current route with everything that is needed to calculate what a stop would change, see Router::plan()
 *
 * It is a copy that any thread can use, also when the router has another route in the meantime. It keeps the maps of
 * the route open, so it shouldn't be kept for longer than a search.
 */
struct RoutePlan {
    std::shared_ptr<const RouteResult> route;
    RouteProgress progress;
    /** The vehicle, its profile, the options of the driver, the traffic and the remaining destinations */
    RouteRequest request;
    /** The one that has made the route: the times of another one are different */
    std::shared_ptr<RoutingBackend> backend;
    /** What the next route stays on, like for the router itself. See RoutingBackend::Task, one of them is always
     * `nullptr`. A detour that is calculated without them can be a quarter of an hour wrong. */
    std::shared_ptr<const RouteResult> chosen, last;
    int stay = 0;
};
