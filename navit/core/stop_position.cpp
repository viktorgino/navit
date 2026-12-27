#include "core/stop_position.h"

#include <limits>

#include "core/geometry.h"
#include "core/route_corridor.h"

int best_stop_position(
    const std::optional<GeoCoord> &start, std::span<const RouteWaypoint> destinations, const MapCoord &stop) {
    const auto distance = [&stop](Point2i a, Point2i b) { return map_distance(stop.pro, a, b); };
    int best = 0;
    double shortest = std::numeric_limits<double>::infinity();
    std::optional<Point2i> previous = start ? from_geo(stop.pro, *start) : std::nullopt;
    for (int i = 0; i < static_cast<int>(destinations.size()); i++) {
        const Point2i next = destinations[i].pro == stop.pro
                                 ? destinations[i].point
                                 : convert_projection(destinations[i].point, destinations[i].pro, stop.pro);
        double detour = distance(stop.point, next);
        if (previous) detour += distance(*previous, stop.point) - distance(*previous, next);
        if (detour < shortest) {
            shortest = detour;
            best = i;
        }
        previous = next;
    }
    return best;
}

std::optional<int> best_stop_position(const RoutePlan &plan, const MapCoord &stop) {
    const RouteCorridor corridor(plan.route, plan.progress);
    const auto spot = corridor.find(convert_projection(stop.point, stop.pro, plan.route->pro));
    return spot ? std::optional(spot->leg) : std::nullopt;
}
