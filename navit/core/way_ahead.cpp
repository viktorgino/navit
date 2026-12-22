#include "core/way_ahead.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "core/geometry.h"
#include "core/route_follower.h"
#include "core/router.h"
#include "core/tracking.h"

namespace {

/** In meters, a position on the line isn't further away from it. The coordinates of the map are rounded. */
constexpr double rounding = 1.5;
/** In meters, a position on a street that is further away from the route belongs to another way */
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

/** The point that tells the direction of the first meters of a line, nothing if there is no line */
std::optional<Point2i> first_point(std::span<const Point2i> line) {
    std::optional<Point2i> ret;
    for (const Point2i &p : line) {
        if (p == line.front()) continue;
        ret = p;
        if (map_distance(projection_mg, line.front(), p) >= direction_length) break;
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

/**
 * @param matched Whether the position is on a street
 * @return Nothing if the vehicle doesn't follow the route
 */
std::optional<WayAhead> find_route_ahead(
    Point2i position, double direction, double speed, const RouteResult &route, const RouteProgress &progress,
    bool matched) {
    if (route.segments.empty() || !progress.onRoute || progress.turnAround) return std::nullopt;
    const Point2i start = to_mg(progress.position, route.pro);
    WayAhead ret{.line = {start}, .progress = progress};
    PointList &line = ret.line;
    for (const PointList &part : route.geometryAhead(progress, WayAhead::max_distance)) {
        for (const Point2i &p : part) {
            const Point2i c = to_mg(p, route.pro);
            if (line.back() != c) line.push_back(c);
        }
    }

    /* nothing else is known about a position without a street, so what the RouteFollower says is right */
    const double max_side = matched ? max_offset : RouteFollower::max_distance;
    const double distance = map_distance(projection_mg, position, start);
    const std::optional<Point2i> next = first_point(line);
    if (!next) {
        if (distance > max_side) return std::nullopt;
        line.clear();
        return ret;
    }
    const int route_direction = bearing(start, *next);
    if (speed >= min_speed && angle_between(direction, route_direction) > 100) return std::nullopt;

    /* the place beside the position on the line through the start */
    const double x = static_cast<double>(next->x) - start.x, y = static_cast<double>(next->y) - start.y;
    const double part =
        ((static_cast<double>(position.x) - start.x) * x + (static_cast<double>(position.y) - start.y) * y) /
        (x * x + y * y);
    ret.lead = -part * map_distance(projection_mg, start, *next);
    if (matched) {
        if (distance > rounding && distance <= max_behind &&
            angle_between(bearing(position, start), route_direction) <= 45) {
            ret.lead = distance;
            return ret;
        }
        if (distance > max_side) return std::nullopt;
        line.erase(line.begin());
        return ret;
    }

    /* The next positions will be beside the route, too, if that is an error of the receiver. So the vehicle goes on
     * there, and not to the line of the route. */
    const Point2i side{
        static_cast<int>(std::lround(position.x - start.x - x * part)),
        static_cast<int>(std::lround(position.y - start.y - y * part))};
    if (map_distance(projection_mg, start, {start.x + side.x, start.y + side.y}) > max_side ||
        std::abs(ret.lead) > max_behind)
        return std::nullopt;
    for (Point2i &p : line) p = {p.x + side.x, p.y + side.y};
    if (ret.lead <= rounding) line.erase(line.begin());
    return ret;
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
        const bool matched = tracking && tracking->matchedItem;
        if (auto way = find_route_ahead(position, direction, speed, *route->route, route->progress, matched))
            ret = std::move(*way);
    }
    if (!ret.progress && tracking) ret.line = find_street_ahead(*tracking, street);
    limit(position, ret.line);
    return ret;
}
