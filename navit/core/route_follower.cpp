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

RouteFollower::RouteFollower(std::shared_ptr<const RouteLocator> locator, RoutePosition start)
    : m_locator(std::move(locator)), m_progress(m_locator->route()->start()) {
    if (m_locator->route()->segments.empty()) return;
    forgetUnknownStreet(start);
    m_joined = find(start, possible_way(0)).has_value();
    if (!m_joined) m_start_distance = distanceTo(m_progress, start.point);
    m_progress.onRoute = m_joined;
}

void RouteFollower::replaceRoute(std::shared_ptr<const RouteLocator> locator) {
    m_locator = std::move(locator);
    m_progress.route = m_locator->route()->number;
}

RouteFollower::State RouteFollower::update(RoutePosition position) {
    if (m_locator->route()->segments.empty()) return State::Left;
    forgetUnknownStreet(position);
    const auto follow = [this](const RouteProgress &progress) {
        m_progress = progress;
        m_joined = true;
        m_start_distance = 0;
        m_misses = m_later = 0;
        m_leaving.reset();
        return State::OnRoute;
    };
    if (position.estimated) {
        if (!m_known) m_known = m_progress;
    }
    else if (const std::optional<State> state = updateAfterEstimate(position)) {
        return *state;
    }
    const double moved = distanceTo(m_progress, position.point);
    if (const auto found = find(position, possible_way(moved))) return follow(*found);
    if (m_joined && !position.certain && isJustBehind(position)) {
        m_progress.onRoute = true;
        m_misses = m_later = 0;
        m_leaving.reset();
        return State::OnRoute;
    }

    ++m_misses;
    const bool isElsewhere = position.certain || moved > jump_distance + m_start_distance;
    /* a street that the route uses much later can also be a crossing one, it is a shortcut if the vehicle stays there
     */
    const std::optional<RouteProgress> later = find(position, kAnywhere);
    m_later = later ? m_later + 1 : 0;
    if (later && (isElsewhere || m_later >= max_misses)) return follow(*later);
    m_progress.onRoute = false;
    if (isElsewhere) return State::Left;
    /* a street of the route that comes much later or in the other direction is found there, but not by find() */
    const bool isKnown = m_joined && position.routeProbability && *position.routeProbability < 0.5;

    const double radius = 100 + m_start_distance;
    const std::optional<RouteProgress> closest = m_locator->find(
        m_progress, position.point, std::nullopt, radius, 0, std::min(possible_way(moved), distanceToWaypoint()));
    const double distance = closest ? distanceTo(*closest, position.point) : radius;
    const std::optional<int> heading = closest ? headingAt(*closest) : std::nullopt;
    const bool sameDirection = position.heading && heading && angle_between(*position.heading, *heading) <= max_angle;
    if (isKnown && !later && *position.routeProbability <= max_route_probability) {
        if (!m_leaving) m_leaving = position.point;
        const bool isOpposite = position.heading && heading && angle_between(*position.heading, *heading) > 120;
        const double needed = isOpposite                         ? min_opposite_way
                              : distance >= min_leaving_distance ? min_leaving_way
                                                                 : min_parallel_way;
        if (map_distance(m_locator->route()->pro, *m_leaving, position.point) >= needed) return State::Left;
    }
    else {
        m_leaving.reset();
    }

    /* who drives beside the route has to follow the same bends, most of the time only the position is wrong then */
    const int allowed = sameDirection && distance <= max_parallel_distance ? max_parallel_misses : max_misses;
    if (!isKnown && m_misses >= allowed && distance > max_distance + m_start_distance) return State::Left;
    const bool leadsAway = position.heading && !sameDirection && distance >= min_leaving_distance;
    if (!isKnown && m_joined && leadsAway && !later && position.confidence >= min_confidence) return State::Left;

    if (sameDirection && distance <= max_distance &&
        m_progress.remainingDistance - closest->remainingDistance <= possible_way(moved)) {
        m_progress = *closest;
        m_progress.onRoute = false;
    }
    return State::Beside;
}

/**
 * Use the first position after some that were estimated
 *
 * @return Nothing if they weren't, or if the vehicle isn't on the way where it was expected
 */
std::optional<RouteFollower::State> RouteFollower::updateAfterEstimate(const RoutePosition &position) {
    if (!m_known) return std::nullopt;
    const RouteProgress estimated = m_progress;
    m_progress = *std::exchange(m_known, std::nullopt);
    if (position.certain) return std::nullopt;
    const double reach = m_progress.remainingDistance - estimated.remainingDistance +
                         possible_way(distanceTo(estimated, position.point));
    if (const auto found = find(position, reach)) {
        m_progress = *found;
        m_misses = m_later = 0;
        m_leaving.reset();
        return State::OnRoute;
    }
    /* the first ones behind a tunnel are often not exact, and it can also be another street there */
    const std::optional<RouteProgress> closest =
        m_locator->find(m_progress, position.point, std::nullopt, 100, 0, std::min(reach, distanceToWaypoint()));
    m_progress = closest.value_or(estimated);
    if (!closest) return std::nullopt;
    m_progress.onRoute = false;
    m_misses = 1;
    return State::Beside;
}

/** A street that is on none of the maps of the route doesn't tell anything about it */
void RouteFollower::forgetUnknownStreet(RoutePosition &position) const {
    const std::vector<Map> &maps = m_locator->route()->maps;
    if (!position.street || maps.empty() || find_map(maps, position.street->map)) return;
    position.street.reset();
    position.streetDirection = 0;
    position.routeProbability.reset();
    position.lostStreet = true;
}

/** Whether the vehicle drives against the direction of the route. Who knows its street compares that one instead. */
bool RouteFollower::isOpposite(const RoutePosition &position, std::optional<int> heading) {
    return position.lostStreet && position.heading && heading && angle_between(*position.heading, *heading) > 120;
}

double RouteFollower::distanceTo(const RouteProgress &progress, Point2i point) const {
    return map_distance(m_locator->route()->pro, progress.position, point);
}

/** A bit less, so that the first street after the waypoint isn't included. The last destination is no waypoint. */
double RouteFollower::distanceToWaypoint() const {
    const RouteResult &route = *m_locator->route();
    const auto current = route.segments.begin() + static_cast<std::ptrdiff_t>(m_progress.segment);
    const auto next = std::partition_point(
        current, route.segments.end(), [&](const RouteSegment &s) { return s.legIndex == current->legIndex; });
    if (next == route.segments.end()) return kAnywhere;
    return next->distanceTo - (route.totalDistance - m_progress.remainingDistance) - 0.5;
}

/**
 * Find the position on the part of the route that is ahead, but not farther than some meters
 *
 * The way to a waypoint and the one from it often use the same street. Who turns around before the waypoint hasn't
 * been there, so what comes after it is only used if the vehicle can have driven through.
 */
std::optional<RouteProgress> RouteFollower::find(const RoutePosition &position, double ahead) const {
    /* a route that doesn't use streets goes straight to the destination */
    const bool hasStreets = m_locator->hasStreets();
    const std::optional<ItemRef> street = hasStreets ? position.street : std::nullopt;
    const auto search = [&](double distance) {
        std::optional<RouteProgress> ret = m_locator->find(
            m_progress, position.point, street, tolerance(street), hasStreets ? position.streetDirection : 0, distance);
        /* where the route has no street the vehicle seems to be on one beside it */
        if (!ret && street && m_locator->hasLines())
            ret = m_locator->find(m_progress, position.point, ItemRef{}, max_distance, 0, distance);
        if (ret && isOpposite(position, headingAt(*ret))) ret.reset();
        return ret;
    };

    const double toWaypoint = distanceToWaypoint();
    if (const std::optional<RouteProgress> ret = search(std::min(ahead, toWaypoint))) return ret;
    if (ahead == kAnywhere || ahead < toWaypoint) return std::nullopt;
    const std::optional<RouteProgress> ret = search(ahead);
    return ret && m_progress.remainingDistance - ret->remainingDistance <= ahead ? ret : std::nullopt;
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
        if (!closest || map_distance(route.pro, closest->point, position.point) >= tolerance(position.street)) continue;
        const auto point = static_cast<std::size_t>(closest->segment);
        if (!isOpposite(position, bearing(segment.coords[point], segment.coords[point + 1]))) return true;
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
