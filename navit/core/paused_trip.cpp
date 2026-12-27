#include "core/paused_trip.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <set>
#include <unordered_set>
#include <utility>

#include "core/geometry.h"
#include "core/map_transform.h"
#include "core/router.h"
#include "core/tracking.h"

/** In meters. More than the vehicle moves between two positions, but a part of the route that comes much later can be
 * on the same street, and the stops before it aren't done then. */
static constexpr double max_step = 500;
/** In meters, how far the vehicle can be beside the route if its street isn't known */
static constexpr double max_beside = 30;

PausedTrip::PausedTrip(
    std::vector<RouteWaypoint> destinations, const RouteState &last, double reached_distance,
    std::shared_ptr<const RouteResult> chosen)
    : m_destinations(std::move(destinations)),
      m_progress(last.progress),
      m_reached_distance(reached_distance),
      m_chosen(std::move(chosen)) {
    /* the router may not have calculated the one to the last stop yet */
    if (last.route->segments.empty() || last.route->waypoints != m_destinations) return;
    m_route = std::make_shared<const RouteLocator>(last.route);
    if (!last.route->isUsual) m_chosen = last.route;
}

bool PausedTrip::update(const TrackingUpdate &position) {
    bool has_changed = false;
    while (!m_destinations.empty() && isNextReached(position)) {
        m_destinations.erase(m_destinations.begin());
        m_leg++;
        has_changed = true;
    }
    return has_changed;
}

/** As in Router::destinationReached(), but the vehicle doesn't have to follow the route */
bool PausedTrip::isNextReached(const TrackingUpdate &position) {
    if (!m_route) {
        const RouteWaypoint &next = m_destinations.front();
        const Point2i place = convert_projection(next.point, next.pro, position.pro);
        return map_distance(position.pro, position.snappedMapCoord, place) <= m_reached_distance;
    }
    const RouteResult &route = *m_route->route();
    const Point2i point = convert_projection(position.snappedMapCoord, position.pro, route.pro);
    const auto found =
        m_route->find(m_progress, point, position.matchedItem, max_beside, position.streetDirection, max_step);
    if (found) m_progress = *found;

    const auto next_leg =
        std::ranges::find_if(route.segments, [&](const RouteSegment &segment) { return segment.legIndex > m_leg; });
    const auto passed = route.segments.begin() + static_cast<std::ptrdiff_t>(m_progress.segment);
    if (passed >= next_leg) return true;
    const RouteSegment &last = *std::prev(next_leg);
    if (found) {
        const int driven = route.totalDistance - m_progress.remainingDistance;
        return last.distanceTo + last.length - driven <= m_reached_distance;
    }
    /* he may have taken another way there, but a street next to it is something else */
    const bool is_in_street = !position.matchedItem || *position.matchedItem == last.item;
    return is_in_street && !last.coords.empty() &&
           map_distance(route.pro, point, last.coords.back()) <= m_reached_distance;
}

std::optional<uint64_t> find_same_way(
    std::span<const std::shared_ptr<const RouteResult>> routes, uint64_t current, const RouteResult &chosen) {
    /* the vehicle can be somewhere else by now, so it doesn't have to be exactly the same */
    constexpr double max_part = 0.1;
    constexpr int always_similar = 300; /* in meters */

    /* the streets of a new version of a map have other numbers, but nearly all of them still have the same line */
    using Line = std::array<int64_t, 3>;
    const auto line_of = [](const RouteSegment &segment) {
        /* it is the same in both directions */
        Line ret{0, 0, static_cast<int64_t>(segment.coords.size())};
        for (const Point2i &point : segment.coords) {
            ret[0] += point.x;
            ret[1] += point.y;
        }
        return ret;
    };
    std::unordered_set<ItemRef, ItemRefHash> streets;
    std::set<Line> lines;
    std::set<MapId> maps;
    for (const RouteSegment &segment : chosen.segments) {
        streets.insert(segment.item);
        maps.insert(segment.item.map);
        lines.insert(line_of(segment));
    }
    const auto is_on_the_way = [&](const RouteSegment &segment, projection pro) {
        if (maps.contains(segment.item.map)) return streets.contains(segment.item);
        return pro == chosen.pro && lines.contains(line_of(segment));
    };
    const auto get_other_streets = [&](const RouteResult &route) {
        int ret = 0;
        for (const RouteSegment &segment : route.segments) {
            if (!is_on_the_way(segment, route.pro)) ret += segment.length;
        }
        return ret;
    };

    const RouteResult *best = nullptr;
    int best_length = 0;
    for (const std::shared_ptr<const RouteResult> &route : routes) {
        const int length = get_other_streets(*route);
        const bool is_better = !best || length < best_length || (length == best_length && route->number == current);
        if (!is_better) continue;
        best = route.get();
        best_length = length;
    }
    if (!best || best->number == current) return std::nullopt;
    if (best_length > std::max<double>(always_similar, best->totalDistance * max_part)) return std::nullopt;
    return best->number;
}
