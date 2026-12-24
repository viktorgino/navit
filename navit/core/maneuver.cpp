#include "core/maneuver.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <span>

#include "core/geometry.h"
#include "core/route.h"
#include "core/street_flags.h"

namespace {

int normalizeAngle180(int delta) {
    delta %= 360;
    if (delta > 180) delta -= 360;
    if (delta < -180) delta += 360;
    return delta;
}

bool isMotorwayLike(ItemType type) {
    return type == type_highway_land || type == type_highway_city || type == type_street_n_lanes;
}

int segmentEntryBearing(const RouteSegment &seg) {
    if (seg.coords.size() < 2) return 0;
    for (std::size_t i = 1; i < seg.coords.size(); ++i) {
        if (seg.coords[i] != seg.coords[0]) return bearing(seg.coords[0], seg.coords[i]);
    }
    return 0;
}

int segmentExitBearing(const RouteSegment &seg) {
    if (seg.coords.size() < 2) return 0;
    const Point2i end = seg.coords.back();
    for (int i = static_cast<int>(seg.coords.size()) - 2; i >= 0; --i) {
        if (seg.coords[i] != end) return bearing(seg.coords[i], end);
    }
    return 0;
}

bool isUnnamed(const StreetNames &names) { return names.name.isEmpty() && names.systematic.isEmpty(); }

bool isOneway(const RouteSegment &segment) { return (segment.flags & (AF_ONEWAY | AF_ONEWAYREV)) != 0; }

/**
 * @brief Whether the driver has a choice where a segment ends
 *
 * One other road is enough, except where both ends of a closed street meet: who drives on in the same street there only
 * passes the road that leads to it. A route without items of a map can't have this case, its items are all the same.
 */
bool isJunction(const RouteSegment &prev, const RouteSegment &next) {
    const bool isClosedStreet = prev.item.map != MapId::None && prev.item == next.item;
    return prev.branches.size() > (isClosedStreet ? 1U : 0U);
}

/** Get the bend from the end of a segment to the start of the next one in degrees, positive to the right */
int bendBetween(const RouteSegment &prev, const RouteSegment &next) {
    return normalizeAngle180(segmentEntryBearing(next) - segmentExitBearing(prev));
}

/**
 * @brief Whether the driver could leave a road by mistake where it bends
 *
 * The carriageways of a road split and join at roundabouts and traffic islands. That is a bend with other streets on
 * the map, but the driver only follows the road. It is different if the road isn't the obvious way.
 */
bool hasOtherWay(const RouteSegment &prev, const RouteSegment &next) {
    const int before = segmentExitBearing(prev), after = segmentEntryBearing(next);
    const int bend = std::abs(normalizeAngle180(after - before));
    const bool isJoin = isOneway(prev) && !isOneway(next), isSplit = !isOneway(prev) && isOneway(next);
    for (const RouteBranch &branch : prev.branches) {
        if (!branch.isDrivable) continue;
        if (!isJoin && !isSplit) return true;
        const int fromAhead = std::abs(normalizeAngle180(branch.bearing - before));
        const int fromRoute = std::abs(normalizeAngle180(branch.bearing - after));
        const bool isOtherCarriageway = isJoin && branch.isOneway && branch.type == next.item.type && fromRoute > 90;
        if (isOtherCarriageway) continue;
        if (fromAhead <= 45 || fromRoute <= 45) return true;
        /* no street goes straight on, for example at a T junction, so the driver has to choose a side */
        if (fromAhead <= (bend >= 45 ? 120 : bend + 10)) return true;
    }
    return false;
}

/** Get the sum of all bends of a line in degrees, positive to the right. A circle has 360. */
int bendOf(std::span<const Point2i> line) {
    int ret = 0;
    std::optional<int> last;
    for (std::size_t i = 1; i < line.size(); ++i) {
        if (line[i] == line[i - 1]) continue;
        const int current = bearing(line[i - 1], line[i]);
        if (last) ret += normalizeAngle180(current - *last);
        last = current;
    }
    return ret;
}

/** Get the point of a line in a distance in meters from its start, or its end */
Point2i pointAt(projection pro, std::span<const Point2i> line, double distance) {
    for (std::size_t i = 1; i < line.size(); ++i) {
        const Point2i a = line[i - 1], b = line[i];
        const double length = map_distance(pro, a, b);
        if (length > 0 && length >= distance) {
            const double part = distance / length;
            return {
                a.x + static_cast<int>(std::lround(part * (b.x - a.x))),
                a.y + static_cast<int>(std::lround(part * (b.y - a.y)))};
        }
        distance -= length;
    }
    return line.back();
}

/**
 * @brief Get the direction of a road at a roundabout, away from it, as the driver sees it
 *
 * The carriageways often come from both sides in a Y-shape at the roundabout, so the first third of the distance isn't
 * looked at.
 *
 * @param first The segment next to the roundabout
 * @param step 1 for the road after the roundabout, -1 for the one before it
 * @param distance Up to there in meters. It ends earlier at a turn, which is another maneuver, and at a waypoint.
 * @return In degrees. Nothing if the route has no road there.
 */
std::optional<int> roadBearing(const RouteResult &route, std::size_t first, int step, double distance) {
    const std::vector<RouteSegment> &segments = route.segments;
    PointList line;
    /* it also ends behind index 0, because that is the largest number then */
    for (std::size_t i = first; i < segments.size(); i += step) {
        const RouteSegment &segment = segments[i];
        if (segment.isRoundabout() || segment.legIndex != segments[first].legIndex) break;
        if (i != first) {
            const RouteSegment &last = segments[i - step];
            const int bend = step > 0 ? bendBetween(last, segment) : bendBetween(segment, last);
            const bool joined = isOneway(last) && !isOneway(segment); /* the carriageways, not a turn */
            if (std::abs(bend) >= 45 && !joined) break;
        }
        if (step > 0)
            line.insert(line.end(), segment.coords.begin(), segment.coords.end());
        else
            line.insert(line.end(), segment.coords.rbegin(), segment.coords.rend());
        if (polyline_length(route.pro, line) >= distance) break;
    }
    distance = std::min(distance, polyline_length(route.pro, line));
    if (distance <= 0) return std::nullopt;
    return bearing(pointAt(route.pro, line, distance / 3), pointAt(route.pro, line, distance));
}

/**
 * @brief Find out on which side a roundabout is driven around, and into which direction the route leaves it
 *
 * @param begin The first segment of the roundabout, but not of the route
 * @param end The one after its last segment, may be the end of the route
 */
void setRoundaboutDirection(RouteManeuver &maneuver, const RouteResult &route, std::size_t begin, std::size_t end) {
    const std::vector<RouteSegment> &segments = route.segments;
    PointList inside;
    for (std::size_t i = begin; i < end; ++i)
        inside.insert(inside.end(), segments[i].coords.begin(), segments[i].coords.end());
    if (segments[end - 1].coords.empty()) return;

    /* The way to the first exit is often a straight line, only the whole roundabout says to which side it goes */
    const auto whole = std::ranges::find(route.roundabouts, begin, &RouteRoundabout::firstSegment);
    const PointList &circle = whole != route.roundabouts.end() ? whole->line : inside;
    const bool closed = circle.back() == circle.front();
    const int bend = bendOf(circle);
    int side = bend;
    if (!closed) {
        /* Not all of it is known. The bends at the entry and at the exit go to the other side. */
        side -= bendBetween(segments[begin - 1], segments[begin]);
        if (end < segments.size()) side -= bendBetween(segments[end - 1], segments[end]);
    }
    maneuver.roundaboutLeft = side > 0;

    const double angle = std::max(std::abs(bend), 90) * std::numbers::pi / 180;
    const double length = polyline_length(route.pro, circle), radius = length / angle;
    const double distance = std::max(3 * radius, 30.);
    const int before =
        roadBearing(route, begin - 1, -1, distance).value_or(segmentEntryBearing(segments[begin]) + 180) + 180;
    const int after = roadBearing(route, end, 1, distance).value_or(bearing(inside.front(), inside.back()));

    /* The roads may bend, but the arrow must not contradict the way around the roundabout: back at the last exit isn't
     * sharply back at the first one, and the first exit isn't straight on. The direction changes by the part of the
     * circle that is used, less the bends at the entry and at the exit, which are between 30 and 90 degrees each. If
     * the circle isn't known, it only decides between the two ways back. */
    const int sign = maneuver.roundaboutLeft ? 1 : -1;
    const double used =
        closed && length > 0 ? 360 * polyline_length(route.pro, inside) / length : sign * bendOf(inside);
    const int expected = qRound(used) - 120, limit = closed ? 60 : 180;
    const int turn = expected + std::clamp(normalizeAngle180(sign * (after - before) - expected), -limit, limit);
    maneuver.roundaboutTurn = sign * std::clamp(turn, -180, 180);
}

/** Whether a road leads out of a roundabout. There can be another roundabout at the same place, and one-way streets
 * that only lead into it. */
bool isExit(const RouteBranch &branch) { return !branch.isRoundabout && branch.isDrivable; }

ManeuverAction classifyTurn(int delta, bool hasBranches, bool leavingMotorway, bool enteringMotorway, bool sameRoad) {
    if (leavingMotorway) return delta < 0 ? ManeuverAction::ExitLeft : ManeuverAction::ExitRight;
    if (enteringMotorway) return delta < 0 ? ManeuverAction::MergeLeft : ManeuverAction::MergeRight;

    const int absDelta = std::abs(delta);
    if (absDelta >= 150) return delta < 0 ? ManeuverAction::UTurnLeft : ManeuverAction::UTurnRight;
    if (absDelta >= 115) return delta < 0 ? ManeuverAction::SharpLeft : ManeuverAction::SharpRight;
    if (absDelta >= 45) return delta < 0 ? ManeuverAction::Left : ManeuverAction::Right;
    if (absDelta >= 20) return delta < 0 ? ManeuverAction::SlightLeft : ManeuverAction::SlightRight;

    // Slight fork (< 20 deg): keep left/right only if there are other branches and we leave the current road name
    if (hasBranches && !sameRoad && absDelta >= 8) {
        return delta < 0 ? ManeuverAction::KeepLeft : ManeuverAction::KeepRight;
    }
    return ManeuverAction::None;
}

/** Get what the driver is told where one segment follows another one, `None` if nothing. Not for roundabouts. */
ManeuverAction classifyBend(const RouteSegment &prev, const RouteSegment &next) {
    const int delta = bendBetween(prev, next);
    const bool leavingMotorway = isMotorwayLike(prev.item.type) && next.item.type == type_ramp;
    const bool enteringMotorway = prev.item.type == type_ramp && isMotorwayLike(next.item.type);
    const bool sameName = !prev.names.name.isEmpty() && prev.names.name == next.names.name;
    const bool sameSys = !prev.names.systematic.isEmpty() && prev.names.systematic == next.names.systematic;
    const bool hasBranches = isJunction(prev, next);

    // Trivial bend / way split with no intersection branches and no ramp/motorway transition -> merge silently
    if (!hasBranches && !leavingMotorway && !enteringMotorway && std::abs(delta) < 115) return ManeuverAction::None;

    const bool sameRoad = sameName || sameSys;
    const bool followsRoad =
        sameRoad || (isUnnamed(prev.names) && isUnnamed(next.names) && prev.item.type == next.item.type);
    if (followsRoad && std::abs(delta) < 75 && !leavingMotorway && !enteringMotorway && !hasOtherWay(prev, next))
        return ManeuverAction::None;
    return classifyTurn(delta, hasBranches, leavingMotorway, enteringMotorway, sameRoad);
}

/* A turn over a road with two carriageways has two bends with a link of some meters between them, but the driver only
 * turns once. These are the limits for that. */

/** In meters, the longest link. The carriageways are the lines in their middle, so this is a wide road with a wide
 * reservation. Behind a longer link there can be houses between the roads, these are other streets then. */
constexpr int maxLink = 30;
/** In degrees, how far two carriageways may be from opposite directions. They often come together at a junction. */
constexpr int maxCarriagewayAngle = 45;
/** In degrees, a link has at least this angle to the carriageways. It is a part of one of them otherwise. */
constexpr int minLinkAngle = 20;
/** In degrees, all bends of a turn that go to its other side. With more than that, it is a right turn and a left turn.
 */
constexpr int maxOtherSide = 20;

/** A street has another type in a town than outside of it */
enum item_type withoutTown(ItemType type) {
    switch (type) {
        case type_street_1_city:
            return type_street_1_land;
        case type_street_2_city:
            return type_street_2_land;
        case type_street_3_city:
            return type_street_3_land;
        case type_street_4_city:
            return type_street_4_land;
        default:
            return type;
    }
}

/** A one-way road at a junction */
struct Carriageway {
    enum item_type kind;
    int bearing; /**< Where the vehicles drive to, in degrees */
};

/**
 * @brief Get the one-way roads where a segment ends that can be a carriageway of a road with crossings
 *
 * @param own The one before or after the junction that is not the link
 */
std::vector<Carriageway> carriagewaysAt(const RouteSegment &segment, const RouteSegment &own, int ownBearing) {
    std::vector<Carriageway> ret;
    const auto add = [&ret](ItemType type, int bearing) {
        switch (type) {
            case type_ramp:
            case type_highway_land:
            case type_highway_city:
            /* the ways in a car park are also one-way and close to each other, but only cars are between them */
            case type_street_service:
            case type_street_parking_lane:
                return;
            default:
                ret.push_back({.kind = withoutTown(type), .bearing = bearing});
        }
    };
    if (isOneway(own)) add(own.item.type, ownBearing);
    for (const RouteBranch &branch : segment.branches) {
        if (branch.isOneway && !branch.isRoundabout)
            add(branch.type, branch.isDrivable ? branch.bearing : branch.bearing + 180);
    }
    return ret;
}

/** Whether the two segments can be the same road, for who drives back on it */
bool isSameRoad(const RouteSegment &a, const RouteSegment &b) {
    if (withoutTown(a.item.type) != withoutTown(b.item.type)) return false;
    if (isUnnamed(a.names) || isUnnamed(b.names)) return true;
    return (!a.names.name.isEmpty() && a.names.name == b.names.name) ||
           (!a.names.systematic.isEmpty() && a.names.systematic == b.names.systematic);
}

/**
 * @brief Whether the driver goes back on the same road
 *
 * @param link The last segment between the two
 */
bool isUTurn(const RouteSegment &prev, const RouteSegment &link, const RouteSegment &next) {
    if (!isSameRoad(prev, next)) return false;
    /* A road that ends with a loop also comes back, but it goes on at none of the two junctions. The driver only
     * follows it there. */
    const auto goesOn = [](const RouteBranch &branch, int angle) {
        return std::abs(normalizeAngle180(branch.bearing - angle)) <= maxCarriagewayAngle;
    };
    const int before = segmentExitBearing(prev), after = segmentEntryBearing(next);
    return std::ranges::any_of(prev.branches, [&](const RouteBranch &b) { return goesOn(b, before); }) ||
           std::ranges::any_of(link.branches, [&](const RouteBranch &b) { return goesOn(b, after + 180); });
}

/** Several bends that are one turn for the driver */
struct WholeTurn {
    std::size_t next; /**< The segment after the last bend */
    ManeuverAction action;
};

/**
 * @brief Find out whether the driver turns over a road with two carriageways
 *
 * That is so if there is a one-way road at both ends of a short link, both are of the same kind, and they lead into
 * opposite directions. The route may come from one of them, turn into one of them, both (this is a U-turn) or only
 * cross them. Without this, streets that are close to each other can't be told from a wide junction, and the driver has
 * to choose the right one of them.
 *
 * @param first The segment before the first bend
 * @return Nothing if the bend after the segment is a turn of its own
 */
std::optional<WholeTurn> findWholeTurn(const RouteResult &route, std::size_t first) {
    const std::vector<RouteSegment> &segments = route.segments;
    const RouteSegment &prev = segments[first];
    if (prev.coords.empty() || prev.isRoundabout()) return std::nullopt;
    const std::vector<Carriageway> near = carriagewaysAt(prev, prev, segmentExitBearing(prev));
    if (near.empty()) return std::nullopt;

    int left = 0, right = 0; /* the sums of the bends */
    const auto add = [&](int bend) { (bend < 0 ? left : right) += std::abs(bend); };
    int length = 0;
    for (std::size_t i = first + 1; i + 1 < segments.size(); ++i) {
        const RouteSegment &link = segments[i], &next = segments[i + 1];
        length += link.length;
        if (length > maxLink || link.isRoundabout() || next.isRoundabout() || next.legIndex != prev.legIndex ||
            link.coords.empty())
            return std::nullopt;
        add(bendBetween(segments[i - 1], link));
        add(bendOf(link.coords));

        const int across = bearing(prev.coords.back(), link.coords.back());
        const auto isAcross = [across](const Carriageway &road) {
            const int angle = std::abs(normalizeAngle180(road.bearing - across));
            return angle >= minLinkAngle && angle <= 180 - minLinkAngle;
        };
        const std::vector<Carriageway> far = carriagewaysAt(link, next, segmentEntryBearing(next));
        const bool isBetweenCarriageways = std::ranges::any_of(near, [&](const Carriageway &a) {
            return isAcross(a) && std::ranges::any_of(far, [&](const Carriageway &b) {
                       const int angle = std::abs(normalizeAngle180(a.bearing - b.bearing));
                       return a.kind == b.kind && isAcross(b) && angle >= 180 - maxCarriagewayAngle;
                   });
        });
        if (!isBetweenCarriageways) continue;

        add(bendBetween(link, next));
        if (std::min(left, right) >= maxOtherSide) return std::nullopt;
        const int bend = right - left;
        if (std::abs(std::abs(bend) - 180) <= maxCarriagewayAngle && isUTurn(prev, link, next))
            return WholeTurn{i + 1, bend < 0 ? ManeuverAction::UTurnLeft : ManeuverAction::UTurnRight};
        const ManeuverAction action = classifyTurn(bend, true, false, false, false);
        /* back on another street are two turns, and a way that goes straight on isn't one */
        if (action == ManeuverAction::None || action == ManeuverAction::UTurnLeft ||
            action == ManeuverAction::UTurnRight)
            return std::nullopt;
        return WholeTurn{i + 1, action};
    }
    return std::nullopt;
}

/** What the driver sees after the maneuver */
void setTarget(RouteManeuver &maneuver, const RouteSegment &segment) {
    maneuver.segmentLength = segment.length;
    maneuver.streetName = segment.names.name;
    maneuver.streetNameSystematic = segment.names.systematic;
    maneuver.destination = segment.names.destination;
    maneuver.nextRoadType = segment.item.type;
}

}  // namespace

std::vector<RouteManeuver> find_maneuvers(const RouteResult &route) {
    const std::vector<RouteSegment> &segments = route.segments;
    if (segments.empty()) return {};
    std::vector<RouteManeuver> ret;

    /* the street next to a waypoint can be some way from it */
    const auto distanceToPlace = [&](Point2i end, int leg) {
        if (static_cast<std::size_t>(leg) >= route.waypoints.size()) return 0;
        const RouteWaypoint &place = route.waypoints[leg];
        return static_cast<int>(map_distance(route.pro, end, convert_projection(place.point, place.pro, route.pro)));
    };

    RouteManeuver turnAround{
        .action = ManeuverAction::UTurnLeft,
        .onlyTurnAround = true,
        .position = route.startPos,
        .roadType = segments.front().item.type};
    setTarget(turnAround, segments[0]);
    turnAround.destination.clear();
    ret.push_back(turnAround);

    /* The segments of the last roundabout that was entered on the way, or between the bends of the last whole turn */
    std::size_t insideBegin = 0, insideEnd = 0;
    for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
        const RouteSegment &prev = segments[i];
        const RouteSegment &next = segments[i + 1];
        const Point2i junctionPos = prev.coords.empty() ? Point2i{} : prev.coords.back();
        RouteManeuver maneuver{
            .segment = i,
            .firstSegment = i < insideEnd ? insideBegin : 0,
            .distanceTo = next.distanceTo,
            .durationTo = next.durationTo,
            .position = junctionPos,
            .roadType = prev.item.type};

        // Intermediate waypoint boundary
        if (next.legIndex > prev.legIndex) {
            maneuver.action = ManeuverAction::Waypoint;
            maneuver.distanceToPlace = distanceToPlace(junctionPos, prev.legIndex);
            ret.push_back(std::move(maneuver));
            continue;
        }

        // Roundabout entry: collapse entire roundabout span into a single RoundaboutExit maneuver
        if (!prev.isRoundabout() && next.isRoundabout()) {
            int exitCount = 0;
            std::size_t j = i + 1;
            while (j < segments.size() && segments[j].isRoundabout()) {
                if (j > i + 1) exitCount += static_cast<int>(std::ranges::count_if(segments[j - 1].branches, isExit));
                ++j;
            }
            // The exit we actually take is the next exit after any passed intermediate exits
            ++exitCount;

            maneuver.action = ManeuverAction::RoundaboutExit;
            maneuver.exitNumber = exitCount;
            setRoundaboutDirection(maneuver, route, i + 1, j);
            maneuver.roadType = type_roundabout;
            if (j < segments.size()) setTarget(maneuver, segments[j]);
            maneuver.lengthInside =
                (j < segments.size() ? segments[j].distanceTo : route.totalDistance) - next.distanceTo;
            maneuver.durationInside =
                (j < segments.size() ? segments[j].durationTo : route.totalTime) - next.durationTo;
            ret.push_back(std::move(maneuver));
            insideBegin = i + 1;
            insideEnd = j;
            continue;
        }

        // Skip transitions inside an already-entered roundabout
        if (prev.isRoundabout() && next.isRoundabout()) continue;

        maneuver.action = classifyBend(prev, next);
        if (maneuver.action == ManeuverAction::None) continue;
        if (const std::optional<WholeTurn> turn = i < insideEnd ? std::nullopt : findWholeTurn(route, i)) {
            const RouteSegment &target = segments[turn->next];
            maneuver.action = turn->action;
            maneuver.lengthInside = target.distanceTo - next.distanceTo;
            maneuver.durationInside = target.durationTo - next.durationTo;
            setTarget(maneuver, target);
            ret.push_back(std::move(maneuver));
            insideBegin = i + 1;
            insideEnd = turn->next;
            continue;
        }
        setTarget(maneuver, next);
        ret.push_back(std::move(maneuver));
    }

    const Point2i end = segments.back().coords.empty() ? Point2i{} : segments.back().coords.back();
    ret.push_back(
        {.action = ManeuverAction::Arrive,
         .segment = segments.size() - 1,
         .distanceTo = route.totalDistance,
         .durationTo = route.totalTime,
         .position = end,
         .roadType = segments.back().item.type,
         .distanceToPlace = distanceToPlace(end, segments.back().legIndex)});
    return ret;
}

RouteResult skip_waypoint(const RouteResult &route) {
    RouteResult ret = route;
    if (!ret.waypoints.empty()) ret.waypoints.erase(ret.waypoints.begin());
    for (RouteSegment &segment : ret.segments) segment.legIndex = std::max(segment.legIndex - 1, 0);

    const auto waypoint = std::ranges::find(ret.maneuvers, ManeuverAction::Waypoint, &RouteManeuver::action);
    if (waypoint == ret.maneuvers.end()) return ret;
    const RouteSegment &prev = ret.segments[waypoint->segment], &next = ret.segments[waypoint->segment + 1];
    const int delta = bendBetween(prev, next);
    /* The place is usually beside a street and not at a crossing, so only a real turn is told. A roundabout that begins
     * or ends there is left out, find_maneuvers() doesn't look at it either. */
    if (std::abs(delta) < 45 || prev.isRoundabout() || next.isRoundabout()) {
        ret.maneuvers.erase(waypoint);
        return ret;
    }
    waypoint->action = classifyTurn(delta, true, false, false, false);
    waypoint->distanceToPlace = 0;
    setTarget(*waypoint, next);
    return ret;
}
