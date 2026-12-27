#pragma once

#include <atomic>

#include "navit_core_export.h"

struct RouteGraph;
struct RouteResult;

/**
 * @brief Add to a route what is told to the driver: the names of its streets, the signs, the other roads at the
 * junctions and the whole roundabouts
 *
 * They are copied, so that the route needs neither the graph nor the maps for it any more. The names are read from the
 * maps, this takes a while. So it is only done for a route that is really used, and where it is calculated.
 *
 * @param graph The one that the route was found in
 * @param canceled The route isn't needed any more if this is set, and it isn't complete then
 */
NAVIT_CORE_EXPORT void add_route_details(
    RouteResult &route, const RouteGraph &graph, const std::atomic<bool> *canceled = nullptr);
