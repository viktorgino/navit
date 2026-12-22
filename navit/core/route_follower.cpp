#include "core/route_follower.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>

#include "core/geometry.h"

namespace {

constexpr double kAnywhere = std::numeric_limits<double>::infinity();

/** How far the vehicle can have got on the route if it has moved some distance, because of bends and noise */
double possible_way(double distance) { return distance * 1.5 + 100; }

/** How far a position can be from the line of the route in meters if it is on the route. A street can go on where the
 * route turns off, so there is less space if the position is on the line of a street already. */
double tolerance(const std::optional<ItemRef> &street) { return street ? 10 : RouteFollower::max_distance; }

int angle_between(int a, int b) { return std::abs(std::remainder(a - b, 360)); }

}  // namespace

RouteFollower::RouteFollower(std::shared_ptr<const RouteLocator> locator, const RoutePosition &start)
    : m_locator(std::move(locator)), m_progress(m_locator->route()->start()) {
    if (m_locator->route()->segments.empty()) return;
    m_joined = find(start, possible_way(0)).has_value();
    if (!m_joined) m_start_distance = distanceTo(m_progress, start.point);
    m_progress.onRoute = m_joined;
}

RouteFollower::State RouteFollower::update(const RoutePosition &position) {
    if (m_locator->route()->segments.empty()) return State::Left;
    const auto follow = [this](const RouteProgress &progress) {
        m_progress = progress;
        m_joined = true;
        m_start_distance = 0;
        m_misses = 0;
        return State::OnRoute;
    };
    const double moved = distanceTo(m_progress, position.point);
    if (const auto found = find(position, possible_way(moved))) return follow(*found);
    if (m_joined && !position.certain && isJustBehind(position)) {
        m_progress.onRoute = true;
        m_misses = 0;
        return State::OnRoute;
    }

    ++m_misses;
    /* a street that the route uses much later can also be a crossing one, it is a shortcut if the vehicle stays there
     */
    if (position.certain || m_misses >= max_misses) {
        if (const auto found = find(position, kAnywhere)) return follow(*found);
    }
    m_progress.onRoute = false;
    if (position.certain || moved > jump_distance + m_start_distance) return State::Left;

    const double radius = 100 + m_start_distance;
    const std::optional<RouteProgress> closest = m_locator->find(m_progress, position.point, std::nullopt, radius);
    const double distance = closest ? distanceTo(*closest, position.point) : radius;
    const std::optional<int> heading = closest ? headingAt(*closest) : std::nullopt;
    const bool sameDirection = position.heading && heading && angle_between(*position.heading, *heading) <= max_angle;

    if (m_misses >= max_misses && distance > max_distance + m_start_distance) return State::Left;
    const bool leadsAway = position.heading && !sameDirection && distance >= min_leaving_distance;
    if (m_joined && leadsAway && position.confidence >= min_confidence) return State::Left;

    if (sameDirection && distance <= max_distance &&
        m_progress.remainingDistance - closest->remainingDistance <= possible_way(moved)) {
        m_progress = *closest;
        m_progress.onRoute = false;
    }
    return State::Beside;
}

double RouteFollower::distanceTo(const RouteProgress &progress, Point2i point) const {
    return map_distance(m_locator->route()->pro, progress.position, point);
}

/** Find the position on the part of the route that is ahead, but not farther than some meters */
std::optional<RouteProgress> RouteFollower::find(const RoutePosition &position, double ahead) const {
    /* a route that doesn't use streets goes straight to the destination */
    const bool hasStreets = m_locator->route()->segments.front().item.map != nullptr;
    const std::optional<ItemRef> street = hasStreets ? position.street : std::nullopt;
    return m_locator->find(
        m_progress, position.point, street, tolerance(street), hasStreets ? position.streetDirection : 0, ahead);
}

/**
 * Because of the noise the vehicle can seem to be a bit farther than it is. If it is found on the street before the
 * next crossing then, it hasn't left the route.
 */
bool RouteFollower::isJustBehind(const RoutePosition &position) const {
    constexpr double limit = 50;
    if (distanceTo(m_progress, position.point) > limit) return false;
    const RouteResult &route = *m_locator->route();
    const int driven = route.totalDistance - m_progress.remainingDistance;
    for (std::size_t i = m_progress.segment + 1; i-- > 0;) {
        const RouteSegment &segment = route.segments[i];
        if (i < m_progress.segment && segment.distanceTo + segment.length < driven - limit) break;
        if (position.street && segment.item != *position.street) continue;
        if (position.streetDirection && segment.direction != position.streetDirection) continue;
        const std::optional<ClosestPoint> closest = closest_point(segment.coords, position.point);
        if (closest && map_distance(route.pro, closest->point, position.point) < tolerance(position.street))
            return true;
    }
    return false;
}

/** The direction in which the route goes on from a position */
std::optional<int> RouteFollower::headingAt(const RouteProgress &progress) const {
    const std::vector<RouteSegment> &segments = m_locator->route()->segments;
    std::size_t point = progress.point + 1;
    for (std::size_t i = progress.segment; i < segments.size(); ++i, point = 0) {
        const PointList &coords = segments[i].coords;
        for (; point < coords.size(); ++point) {
            if (coords[point] != progress.position) return bearing(progress.position, coords[point]);
        }
    }
    return std::nullopt;
}
