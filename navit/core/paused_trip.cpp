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

std::shared_ptr<const RouteResult> without_maps(const RouteResult &route) {
    auto ret = std::make_shared<RouteResult>(route);
    ret->maps.clear();
    return ret;
}

PausedTrip::PausedTrip(
    std::vector<RouteWaypoint> destinations, const RouteState &last, double reached_distance,
    std::shared_ptr<const RouteResult> chosen, std::shared_ptr<RememberedRoute> remembered)
    : m_destinations(std::move(destinations)),
      m_progress(last.progress),
      m_reached_distance(reached_distance),
      m_chosen(std::move(chosen)),
      m_remembered(std::move(remembered)) {
    /* the router may not have calculated the one to the last stop yet */
    if (last.route->segments.empty() || last.route->waypoints != m_destinations) return;
    const std::shared_ptr<const RouteResult> route = without_maps(*last.route);
    m_route = std::make_shared<const RouteLocator>(route);
    for (const RouteSegment &segment : route->segments) m_maps.insert(segment.item.map);
    if (!route->isUsual) m_chosen = route;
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
    /* the streets of other maps have other numbers, then only the place is known */
    const bool has_other_maps = position.matchedItem && !m_maps.contains(position.matchedItem->map);
    const std::optional<ItemRef> street = has_other_maps ? std::nullopt : position.matchedItem;
    const auto found =
        m_route->find(m_progress, point, street, max_beside, has_other_maps ? 0 : position.streetDirection, max_step);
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
    const bool is_in_street = !street || *street == last.item;
    const double reached = has_other_maps ? std::min(m_reached_distance, max_beside) : m_reached_distance;
    return is_in_street && !last.coords.empty() && map_distance(route.pro, point, last.coords.back()) <= reached;
}

/**
 * @brief Whether a line that begins at the vehicle is the rest of another one, both have to end at the same place
 *
 * @param is_cut The other one begins where the vehicle was before, so that can also be the shorter one
 */
static bool is_rest_of(std::span<const Point2i> line, std::span<const Point2i> other, bool is_cut) {
    /* in units of the map, a place on a line is rounded */
    constexpr int max_distance_squared = 8;
    const auto is_between = [](Point2i point, Point2i a, Point2i b) {
        const auto closest = closest_point(std::array{a, b}, point);
        return closest && closest->distance_squared <= max_distance_squared;
    };
    while (!line.empty() && !other.empty() && line.back() == other.back()) {
        const Point2i last = line.back();
        line = line.first(line.size() - 1);
        other = other.first(other.size() - 1);
        if (line.empty()) return true;
        if (other.empty()) return is_cut;
        if (line.size() == 1 && is_between(line.back(), last, other.back())) return true;
        if (is_cut && other.size() == 1 && is_between(other.back(), last, line.back())) return true;
    }
    return false;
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
    /* the first street of a route is cut off where the vehicle was */
    const auto is_on_a_part = [&](const RouteSegment &first) {
        return std::ranges::any_of(chosen.segments, [&](const RouteSegment &segment) {
            if (segment.coords.empty() || first.coords.empty()) return false;
            if (is_rest_of(first.coords, segment.coords, &segment == &chosen.segments.front())) return true;
            /* or in the other direction */
            return segment.coords.front() == first.coords.back() &&
                   is_rest_of(first.coords, PointList(segment.coords.rbegin(), segment.coords.rend()), false);
        });
    };
    const auto is_on_the_way = [&](const RouteResult &route, const RouteSegment &segment) {
        if (maps.contains(segment.item.map)) return streets.contains(segment.item);
        if (route.pro != chosen.pro) return false;
        return lines.contains(line_of(segment)) || (&segment == &route.segments.front() && is_on_a_part(segment));
    };
    const auto get_other_streets = [&](const RouteResult &route) {
        int ret = 0;
        for (const RouteSegment &segment : route.segments) {
            if (!is_on_the_way(route, segment)) ret += segment.length;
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
