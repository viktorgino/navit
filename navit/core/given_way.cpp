#include "core/given_way.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <span>

#include "core/geometry.h"

namespace {

/** How far the simplified line may be from the original one, in meters. That is less than the error of a receiver. */
constexpr double kTolerance = 4;
/** Simplifying takes much longer for a long line with many bends, so it is done in parts of so many points */
constexpr std::size_t kPart = 1000;
/** Who is so close to the way is on it, in meters. The place where it begins is often a car park. */
constexpr double kNearStart = 100;
/** How far ahead somebody can come back to the way in meters, and so many times more for each meter that he is away
 * from it. Who has driven around a closed road is far away from where he has left it. */
constexpr double kMaxAhead = 5000;
constexpr double kMaxAheadFactor = 3;
/** How many meters nearer the way has to be for each meter that is skipped */
constexpr double kSkipFactor = 0.2;

PointList simplify(const PointList &line) {
    PointList ret;
    for (std::size_t begin = 0; begin + 1 < line.size(); begin += kPart) {
        const std::size_t end = std::min(begin + kPart + 1, line.size());
        const double units = kTolerance * mercator_scale(line[begin].y);
        const PointList part = simplify_line(std::span(line).subspan(begin, end - begin), units * units);
        /* the next part begins where the last one ends */
        ret.insert(ret.end(), part.begin() + (ret.empty() ? 0 : 1), part.end());
    }
    return ret;
}

}  // namespace

std::shared_ptr<const GivenWay> GivenWay::of(const std::vector<std::vector<GeoCoord>> &lines) {
    PointList all;
    std::optional<GeoCoord> last;
    for (const std::vector<GeoCoord> &line : lines) {
        for (const GeoCoord &geo : line) {
            /* The map ends there. The line would go around the whole earth. */
            if (last && std::abs(geo.lng - last->lng) > 180) return nullptr;
            last = geo;
            const std::optional<Point2i> point = from_geo(projection_mg, geo);
            if (point && (all.empty() || all.back() != *point)) all.push_back(*point);
        }
    }
    if (all.size() < 2) return nullptr;
    const double length = polyline_length(projection_mg, all);
    if (!(length >= 1 && length <= max_length)) return nullptr;
    PointList line = simplify(all);
    if (line.size() < 2 || polyline_length(projection_mg, line) < 1) return nullptr;
    return std::make_shared<const GivenWay>(std::move(line));
}

GivenWay::GivenWay(PointList line) : m_line(std::move(line)) {
    m_distances.reserve(m_line.size());
    double length = 0;
    for (std::size_t i = 0; i < m_line.size(); i++) {
        if (i > 0) length += map_distance(projection_mg, m_line[i - 1], m_line[i]);
        m_distances.push_back(length);
    }
}

void GivenWay::setDone(double distance) const {
    distance = std::min(distance, length());
    double last = done();
    while (distance > last && !m_done.compare_exchange_weak(last, distance, std::memory_order_relaxed)) {
    }
}

/** The last point that isn't behind a distance, but never the end */
std::size_t GivenWay::indexAt(double distance) const {
    const auto next = std::upper_bound(m_distances.begin() + 1, m_distances.end() - 1, distance);
    return static_cast<std::size_t>(next - m_distances.begin()) - 1;
}

Point2i GivenWay::at(double distance) const {
    const std::size_t i = indexAt(distance);
    const double length = m_distances[i + 1] - m_distances[i];
    const double part = length > 0 ? std::clamp((distance - m_distances[i]) / length, 0., 1.) : 0;
    const Point2i a = m_line[i], b = m_line[i + 1];
    return {
        a.x + static_cast<int>(std::lround(part * (b.x - a.x))),
        a.y + static_cast<int>(std::lround(part * (b.y - a.y)))};
}

PointList GivenWay::part(double from, double to) const {
    PointList ret{at(from)};
    for (std::size_t i = indexAt(from) + 1; i < m_line.size() && m_distances[i] < to; i++) {
        if (m_line[i] != ret.back()) ret.push_back(m_line[i]);
    }
    const Point2i end = at(to);
    if (ret.size() < 2 || end != ret.back()) ret.push_back(end);
    return ret;
}

GivenWay::Near GivenWay::whereToJoin(Point2i position) const {
    const double begin = done(), away = map_distance(projection_mg, at(begin), position);
    const bool isNew = begin <= 0;
    const double end = isNew ? length() : begin + kMaxAhead + kMaxAheadFactor * away;
    std::optional<Near> ret;
    double lowest = std::numeric_limits<double>::infinity();
    for (std::size_t i = indexAt(begin); i + 1 < m_line.size() && m_distances[i] <= end; i++) {
        const std::optional<ClosestPoint> closest = closest_point(std::span(m_line).subspan(i, 2), position);
        if (!closest) continue;
        const double there = std::max(begin, m_distances[i] + map_distance(projection_mg, m_line[i], closest->point));
        const double distance = map_distance(projection_mg, at(there), position);
        if (isNew && distance > kNearStart) {
            /* where it comes back to this place doesn't matter */
            if (ret) break;
            continue;
        }
        const double cost = distance + (isNew ? 0 : kSkipFactor * (there - begin));
        if (cost < lowest) ret = {.at = there, .distance = distance, .has_begun = true}, lowest = cost;
    }
    return ret.value_or(Near{.at = begin, .distance = away, .has_begun = !isNew});
}
