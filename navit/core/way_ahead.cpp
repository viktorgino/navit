#include "core/way_ahead.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "core/geometry.h"
#include "core/router.h"
#include "core/tracking.h"

namespace {

/** In meters, a position on the line isn't further away from it. The coordinates of the map are rounded. */
constexpr double rounding = 1.5;
/** In meters, a position that wasn't matched to a street can still be on the route */
constexpr double max_offset = 5;
/** In meters, the route stays where it is if a position is a bit behind the last one, see RouteFollower */
constexpr double max_behind = 50;
/** In km/h, a receiver doesn't know the direction of a slow vehicle */
constexpr double min_speed = 10;
/** In meters, the first points can be so close that their direction isn't exact */
constexpr double direction_length = 5;

double angle_between(double a, double b) { return std::abs(std::remainder(a - b, 360)); }

Point2i to_mg(Point2i p, projection pro) {
    return pro == projection_mg ? p : convert_projection(p, pro, projection_mg);
}

/** The direction of the first meters of a line that begins somewhere, nothing if there is no line */
std::optional<int> first_direction(Point2i start, std::span<const Point2i> line) {
    std::optional<int> ret;
    for (const Point2i &p : line) {
        if (p == start) continue;
        ret = bearing(start, p);
        if (map_distance(projection_mg, start, p) >= direction_length) break;
    }
    return ret;
}

/** Leave out what is too far away from the start */
void limit(Point2i start, PointList &line) {
    double left = WayAhead::max_distance;
    for (std::size_t i = 0; i < line.size(); i++) {
        const double length = map_distance(projection_mg, start, line[i]);
        if (length > left) {
            const double part = left / length;
            line[i] = {
                start.x + static_cast<int>(std::lround((static_cast<double>(line[i].x) - start.x) * part)),
                start.y + static_cast<int>(std::lround((static_cast<double>(line[i].y) - start.y) * part))};
            line.resize(i + 1);
            return;
        }
        left -= length;
        start = line[i];
    }
}

/** @return Nothing if the vehicle doesn't follow the route */
std::optional<PointList> find_route_ahead(
    Point2i position, double direction, double speed, const RouteResult &route, const RouteProgress &progress) {
    if (route.segments.empty() || !progress.onRoute || progress.turnAround) return std::nullopt;
    PointList line = {to_mg(progress.position, route.pro)};
    for (const PointList &part : route.geometryAhead(progress, WayAhead::max_distance)) {
        for (const Point2i &p : part) {
            const Point2i c = to_mg(p, route.pro);
            if (line.back() != c) line.push_back(c);
        }
    }

    const double distance = map_distance(projection_mg, position, line.front());
    if (const std::optional<int> route_direction = first_direction(line.front(), std::span(line).subspan(1))) {
        if (speed >= min_speed && angle_between(direction, *route_direction) > 100) return std::nullopt;
        if (distance > rounding && distance <= max_behind &&
            angle_between(bearing(position, line.front()), *route_direction) <= 45)
            return line;
    }
    if (distance > max_offset) return std::nullopt;
    line.erase(line.begin());
    return line;
}

PointList find_street_ahead(const TrackingUpdate &tracking, std::span<const Point2i> street) {
    PointList line;
    const auto segment = static_cast<std::size_t>(std::max(tracking.segmentIndex, 0));
    if (!tracking.matchedItem || !tracking.streetDirection || segment + 1 >= street.size()) return line;
    double length = 0;
    const auto add = [&](Point2i p) {
        line.push_back(to_mg(p, tracking.pro));
        if (line.size() > 1) length += map_distance(projection_mg, line[line.size() - 2], line.back());
        return length < WayAhead::max_distance;
    };
    if (tracking.streetDirection > 0) {
        for (std::size_t i = segment + 1; i < street.size() && add(street[i]);) i++;
    }
    else {
        for (std::size_t i = segment + 1; i-- > 0 && add(street[i]);) {
        }
    }
    return line;
}

}  // namespace

WayAhead find_way_ahead(
    Point2i position, double direction, double speed, const RouteState *route, const TrackingUpdate *tracking,
    std::span<const Point2i> street) {
    WayAhead ret;
    if (route) {
        if (auto line = find_route_ahead(position, direction, speed, *route->route, route->progress)) {
            ret.line = std::move(*line);
            ret.progress = route->progress;
        }
    }
    if (!ret.progress && tracking) ret.line = find_street_ahead(*tracking, street);
    limit(position, ret.line);
    return ret;
}
