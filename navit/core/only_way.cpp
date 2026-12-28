#include "core/only_way.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <span>
#include <utility>

#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/route_follower.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#include "core/tunnel_drive.h"
#include "core/vehicle_profile.h"

OnlyWay only_way(const RouteResult &route, const RouteProgress &progress, double reach, double rest) {
    OnlyWay ret{.streets = {}, .route = route.number};
    if (progress.turnAround || progress.segment >= route.segments.size()) return ret;
    const auto to_mg = [&](Point2i p) {
        return route.pro == projection_mg ? p : convert_projection(p, route.pro, projection_mg);
    };
    const int leg = route.segments[progress.segment].legIndex;
    double distance = 0, limit = reach;
    for (std::size_t i = progress.segment; i < route.segments.size() && distance <= limit; i++) {
        const RouteSegment &segment = route.segments[i];
        if (segment.legIndex != leg) break;
        const bool isFirst = i == progress.segment;
        OnlyWay::Street street{
            .item = segment.item, .direction = segment.direction, .flags = segment.flags, .line = {}};
        if (isFirst) street.line.push_back(to_mg(progress.position));
        for (std::size_t p = isFirst ? progress.point + 1 : 0; p < segment.coords.size(); p++) {
            const Point2i next = to_mg(segment.coords[p]);
            if (!street.line.empty()) {
                if (street.line.back() == next) continue;
                distance += map_distance(projection_mg, street.line.back(), next);
            }
            street.line.push_back(next);
        }
        if (street.line.size() < 2) continue;
        if (segment.flags & AF_UNDERGROUND) limit = distance + rest;
        ret.streets.push_back(std::move(street));
    }
    return ret;
}

std::vector<OnlyWay::Street> streets_after(const Map &map, const VehicleProfile &profile, const OnlyWay::Street &last) {
    const Point2i end = last.line.back();
    std::vector<OnlyWay::Street> ret;
    MapCursor cursor({map}, {.area = CoordRect{end.x - 1, end.y - 1, end.x + 1, end.y + 1}});
    while (MapItem *item = cursor.next()) {
        const std::optional<int> defaultFlags = item->type().defaultFlags();
        if (!defaultFlags || item->ref() == last.item || !profile.road(item->type())) continue;
        const std::span<const Point2i> coords = item->coordsInArea();
        const bool isForward = !coords.empty() && coords.front() == end;
        if (coords.size() < 2 || (!isForward && coords.back() != end)) continue;
        const int flags = item->number(attr_flags).value_or(*defaultFlags);
        if (!profile.allows(flags, true) && !profile.allows(flags, false)) continue;
        OnlyWay::Street next{.item = item->ref(), .direction = isForward ? 1 : -1, .flags = flags, .line = {}};
        next.limit = item->number(attr_maxspeed).value_or(-1);
        /* the coordinates were only valid until the flags were read */
        std::ranges::copy(item->coords(), std::back_inserter(next.line));
        if (!isForward) std::ranges::reverse(next.line);
        /* the other direction of the same street */
        if (next.line[1] == last.line[last.line.size() - 2]) continue;
        if (std::ranges::any_of(ret, [&](const OnlyWay::Street &other) { return other.line == next.line; })) continue;
        ret.push_back(std::move(next));
    }
    return ret;
}

bool is_on_route(const Router *router, const Tracking &tracking) {
    if (!router) return false;
    const RouteState state = router->state();
    if (state.lost || state.route->segments.empty()) return false;
    if (state.progress.onRoute) return true;
    const TrackingUpdate &position = tracking.current();
    return position.confidence < RouteFollower::min_confidence && position.pro == state.route->pro &&
           map_distance(position.pro, position.snappedMapCoord, state.progress.position) < 100;
}

OnlyWay only_way(const Router *router, const Tracking &tracking) {
    if (is_on_route(router, tracking)) {
        const RouteState state = router->state();
        return only_way(*state.route, state.progress, TunnelDrive::reach, TunnelDrive::rest);
    }
    OnlyWay ret = tracking.onlyWay(TunnelDrive::reach, TunnelDrive::rest);
    if (router) ret.route = router->result()->number;
    return ret;
}
