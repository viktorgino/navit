#include "core/route.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

#include "core/geometry.h"
#include "core/street_flags.h"

namespace {

/** The number of segments for each of RouteLocator::m_areas */
constexpr std::size_t kAreaSize = 32;

/** Like closest_point(), but only for the part of the segment that is ahead */
std::optional<ClosestPoint> closestPointAhead(
    const RouteSegment &segment, const RouteProgress &progress, Point2i position) {
    const std::span<const Point2i> coords = segment.coords;
    const std::size_t next = progress.point + 1;
    if (next >= coords.size()) return closest_point(coords, position);

    /* Not from the last position to the next point: it is rounded, and the error would add up on a long line. */
    std::optional<ClosestPoint> ret = closest_point(coords.subspan(progress.point, 2), position);
    if (ret) {
        ret->segment = static_cast<int>(progress.point);
        const Point2i end = coords[next];
        const auto left = [&](Point2i p) {
            return std::hypot(static_cast<double>(end.x) - p.x, static_cast<double>(end.y) - p.y);
        };
        if (left(ret->point) > left(progress.position)) {
            ret->point = progress.position;
            ret->distance_squared = distance_squared(progress.position, position);
        }
    }
    const std::optional<ClosestPoint> rest = closest_point(coords.subspan(next), position);
    if (rest && (!ret || rest->distance_squared < ret->distance_squared)) {
        ret = rest;
        ret->segment += static_cast<int>(next);
    }
    return ret;
}

}  // namespace

int travel_time(int meters, int kmh, int delay) {
    /* so big that nobody drives there, but the sum of some of them still fits */
    if (kmh <= 0) return std::numeric_limits<int>::max() / 4;
    return std::max(static_cast<int>(static_cast<int64_t>(meters) * 36 / kmh) + delay, 1);
}

// ---- RouteSegment

bool RouteSegment::isRoundabout() const { return (flags & AF_ROUNDABOUT) || item.type == type_roundabout; }

// ---- RouteResult

void RouteResult::finalize() {
    totalDistance = 0;
    totalTime = 0;
    roadLengths = {};
    for (RouteSegment &segment : segments) {
        segment.distanceTo = totalDistance;
        segment.durationTo = totalTime;
        totalDistance += segment.length;
        totalTime += segment.duration;
        roadLengths.add(road_kinds(segment.item.type, segment.flags), segment.length);
    }
}

std::optional<StreetClosure> RouteResult::activeClosure(std::size_t segment) const {
    std::optional<StreetClosure> ret;
    for (const RouteClosure &next : closures) {
        if (next.segment < segment || !next.closure.active) continue;
        if (!ret)
            ret = next.closure;
        else if (ret->text() != next.closure.text())
            ret = StreetClosure{.reason = ret->reason == next.closure.reason ? ret->reason : StreetClosure::Reason{}};
    }
    return ret;
}

RouteProgress RouteResult::start() const {
    RouteProgress ret{
        .route = number,
        .remainingDistance = totalDistance,
        .remainingTime = totalTime,
        .turnAround = startReverse,
    };
    if (!segments.empty() && !segments.front().coords.empty()) ret.position = segments.front().coords.front();
    return ret;
}

RouteProgress RouteResult::forkFrom(const RouteResult &other) const {
    const auto same = [](const RouteSegment &a, const RouteSegment &b) {
        return a.item == b.item && a.coords == b.coords;
    };
    RouteProgress ret = start();
    const auto fork = std::ranges::mismatch(segments, other.segments, same).in1;
    if (fork == segments.begin() || fork == segments.end() || fork->coords.empty()) return ret;
    ret.segment = static_cast<std::size_t>(fork - segments.begin());
    ret.position = fork->coords.front();
    ret.remainingDistance = totalDistance - fork->distanceTo;
    ret.remainingTime = totalTime - fork->durationTo;
    ret.turnAround = false;
    return ret;
}

std::vector<PointList> RouteResult::geometryAhead(const RouteProgress &progress, std::optional<double> distance) const {
    std::vector<PointList> ret;
    double length = 0;
    const auto isDone = [&] { return distance && length >= *distance; };
    for (std::size_t i = progress.segment; i < segments.size() && !isDone(); ++i) {
        const PointList &coords = segments[i].coords;
        if (coords.empty()) continue;
        const bool isCurrent = i == progress.segment;
        const Point2i start = isCurrent ? progress.position : coords.front();
        if (ret.empty() || ret.back().back() != start) ret.push_back({start});
        PointList &line = ret.back();
        for (std::size_t j = isCurrent ? progress.point + 1 : 1; j < coords.size() && !isDone(); ++j) {
            if (line.back() == coords[j]) continue;
            if (distance) length += map_distance(pro, line.back(), coords[j]);
            line.push_back(coords[j]);
        }
    }
    std::erase_if(ret, [](const PointList &line) { return line.size() < 2; });
    return ret;
}

std::vector<const RouteManeuver *> RouteResult::maneuversAhead(const RouteProgress &progress, std::size_t count) const {
    std::vector<const RouteManeuver *> ret;
    const auto first =
        std::ranges::partition_point(maneuvers, [&](const RouteManeuver &m) { return m.segment < progress.segment; });
    for (auto it = first; it != maneuvers.end() && ret.size() < count; ++it) {
        if (progress.segment >= it->firstSegment && (progress.turnAround || !it->onlyTurnAround)) ret.push_back(&*it);
    }
    return ret;
}

// ---- RouteLocator

RouteLocator::RouteLocator(std::shared_ptr<const RouteResult> route) : m_route(std::move(route)) {
    const std::vector<RouteSegment> &segments = m_route->segments;
    m_streets.reserve(segments.size());
    m_areas.reserve((segments.size() + kAreaSize - 1) / kAreaSize);
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const bool isStreet = segments[i].item.map != MapId::None;
        m_streets.emplace(isStreet ? segments[i].item : ItemRef{}, i);
        m_hasStreets |= isStreet;
        if (i % kAreaSize == 0) m_areas.emplace_back();
        CoordRect &area = m_areas.back();
        for (const Point2i &p : segments[i].coords) {
            if (area.isEmpty())
                area = CoordRect::at(p);
            else
                area.extend(p);
        }
    }
}

bool RouteLocator::isAhead(const ItemRef &street, const RouteProgress &progress) const {
    const auto [begin, end] = m_streets.equal_range(street);
    return std::any_of(begin, end, [&](const auto &entry) { return entry.second >= progress.segment; });
}

bool RouteLocator::leadsAlong(const ItemRef &street, int direction, const RouteProgress &progress) const {
    constexpr int margin = 50; /* because of the noise the progress can be a bit farther than the vehicle */
    const std::vector<RouteSegment> &segments = m_route->segments;
    if (segments.empty()) return false;
    const int driven = m_route->totalDistance - progress.remainingDistance;
    const int leg = segments[progress.segment].legIndex;
    const auto [begin, end] = m_streets.equal_range(street);
    return std::any_of(begin, end, [&](const auto &entry) {
        const RouteSegment &segment = segments[entry.second];
        if (segment.direction != direction) return false;
        if (entry.second < progress.segment) return segment.distanceTo + segment.length >= driven - margin;
        return segment.legIndex == leg || segment.distanceTo <= driven + margin;
    });
}

std::optional<RouteProgress> RouteLocator::find(
    const RouteProgress &last, Point2i position, const std::optional<ItemRef> &street, double distance, int direction,
    double ahead) const {
    const std::vector<RouteSegment> &segments = m_route->segments;
    const projection pro = m_route->pro;
    const double end = m_route->totalDistance - last.remainingDistance + ahead;

    std::optional<std::size_t> found;
    ClosestPoint closest;
    const auto consider = [&](std::size_t i) {
        if (i < last.segment || segments[i].distanceTo > end) return;
        if (direction && segments[i].direction != direction) return;
        const std::optional<ClosestPoint> candidate = i == last.segment ? closestPointAhead(segments[i], last, position)
                                                                        : closest_point(segments[i].coords, position);
        if (!candidate) return;
        const double candidateDistance = map_distance(pro, position, candidate->point);
        /* the segments of a street are in no particular order */
        if (candidateDistance > distance || (candidateDistance == distance && (!found || i > *found))) return;
        distance = candidateDistance;
        found = i;
        closest = *candidate;
    };

    if (street) {
        const auto [begin, end] = m_streets.equal_range(*street);
        for (auto it = begin; it != end; ++it) consider(it->second);
    }
    else {
        const double unitLength = map_distance(pro, position, {position.x + 1000, position.y}) / 1000;
        /* a bit more, because this length isn't the same everywhere */
        const int margin = static_cast<int>(std::min(distance / unitLength * 1.02 + 2, 1e6));
        const CoordRect nearby{position.x - margin, position.y - margin, position.x + margin, position.y + margin};
        for (std::size_t area = last.segment / kAreaSize; area < m_areas.size(); ++area) {
            if (segments[area * kAreaSize].distanceTo > end) break;
            if (!m_areas[area].intersects(nearby)) continue;
            const std::size_t begin = area * kAreaSize, count = std::min(kAreaSize, segments.size() - begin);
            for (std::size_t i = begin; i < begin + count; ++i) consider(i);
        }
    }
    if (!found) return std::nullopt;

    const RouteSegment &segment = segments[*found];
    auto point = static_cast<std::size_t>(closest.segment);
    while (point + 2 < segment.coords.size() && segment.coords[point + 1] == closest.point) ++point;
    double length = 0;
    Point2i previous = closest.point;
    for (std::size_t i = point + 1; i < segment.coords.size(); ++i) {
        length += map_distance(pro, previous, segment.coords[i]);
        previous = segment.coords[i];
    }
    const int remaining = static_cast<int>(length);
    return RouteProgress{
        .route = m_route->number,
        .segment = *found,
        .point = point,
        .position = closest.point,
        .remainingDistance = m_route->totalDistance - segment.distanceTo - segment.length + remaining,
        .remainingTime = m_route->totalTime - segment.durationTo - segment.duration +
                         travel_time(remaining, segment.speed, segment.delay),
    };
}
