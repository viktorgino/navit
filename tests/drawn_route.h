#pragma once

#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

#include <QList>

#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/item_type.h"
#include "core/maneuver.h"
#include "core/route.h"
#include "core/street_flags.h"

/** Routes that are written by hand. There is no map and no graph. */
namespace DrawnRoute {

inline constexpr int around = AF_ONEWAY | AF_ROUNDABOUT;

/** In meters, x to the east and y to the north */
inline Point2i at(double x, double y) {
    const double degree = 111195;
    return *from_geo(
        projection_mg, {.lat = 52 + y / degree, .lng = -1 + x / degree / std::cos(52 * std::numbers::pi / 180)});
}

/** A place on a circle around the origin, 0 is north and 90 is east */
inline Point2i onCircle(double angle, double radius) {
    const double a = angle * std::numbers::pi / 180;
    return at(std::sin(a) * radius, std::cos(a) * radius);
}

inline RouteSegment street(
    ItemType type, const StreetNames &names, const PointList &coords, const std::vector<RouteBranch> &branches = {},
    int flags = 0) {
    RouteSegment ret;
    ret.item.type = type;
    ret.names = names;
    ret.coords = coords;
    ret.branches = branches;
    ret.flags = flags;
    ret.length = static_cast<int>(polyline_length(projection_mg, coords));
    ret.duration = ret.length;
    return ret;
}

inline RouteResult route(const std::vector<RouteSegment> &segments) {
    RouteResult ret;
    ret.segments = segments;
    ret.finalize();
    return ret;
}

/** Draws a junction as it is with left-hand traffic, or its mirror image for right-hand traffic */
struct Drawing {
    bool left; /**< The traffic */

    PointList line(const std::vector<std::pair<double, double>> &points) const {
        PointList ret;
        for (const auto &[x, y] : points) ret.push_back(at(left ? x : -x, y));
        return ret;
    }
    RouteBranch branch(ItemType type, int bearing, bool isOneway = false, bool isDrivable = true) const {
        return {
            .type = type,
            .bearing = left ? bearing : (360 - bearing) % 360,
            .isOneway = isOneway,
            .isDrivable = isDrivable};
    }
    /** The same action to the other side with right-hand traffic */
    ManeuverAction action(ManeuverAction action) const {
        using enum ManeuverAction;
        static const std::vector<std::pair<ManeuverAction, ManeuverAction>> pairs = {
            {SlightLeft, SlightRight}, {Left, Right},         {SharpLeft, SharpRight},
            {KeepLeft, KeepRight},     {ExitLeft, ExitRight}, {UTurnLeft, UTurnRight}};
        for (const auto &[a, b] : pairs) {
            if (!left && (action == a || action == b)) return action == a ? b : a;
        }
        return action;
    }
    QList<ManeuverAction> actions(const QList<ManeuverAction> &list) const {
        QList<ManeuverAction> ret;
        for (const ManeuverAction a : list) ret << action(a);
        return ret;
    }
};

}  // namespace DrawnRoute
