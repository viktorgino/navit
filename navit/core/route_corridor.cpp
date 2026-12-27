#include "core/route_corridor.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>
#include <utility>

#include "core/geometry.h"
#include "core/street_flags.h"

namespace {

/** The length of the streets that belong to a part of the corridor, in meters */
constexpr double kPartLength = 1000;
/** Where the route can be left for a place, in a straight line in meters. Junctions of motorways can be far apart. */
constexpr double kReach = 12'000;
/** The way on the streets is about so much longer than the straight line */
constexpr double kWinding = 1.35;
/** Beside the route, in m/s: in the streets around the place, and on a longer way to it */
constexpr double kSlow = 9, kFast = 15;
/** So far the way to the place is a slow one, in meters */
constexpr double kSlowWay = 700;
/** To turn off and to turn into the route again, in seconds */
constexpr double kTurn = 10;
/** Often the place is on the other side of a road with separate carriageways, in seconds */
constexpr double kOtherCarriageway = 25;
/** The same for a motorway: the slip road leads to the other side, in seconds. Often there is no bridge for it. */
constexpr double kOtherSide = 90;
/** A place is at the street if it is that close. Nobody drives another way to it then. In meters. */
constexpr double kAtStreet = 40;
/** Where the vehicle is going is seen from this distance in meters. The first streets can lead around some houses. */
constexpr double kDirection = 2000;

/** How long it takes to drive to something that isn't on the route, in seconds */
double time_beside(double distance) {
    const double way = distance * kWinding;
    return std::min(way, kSlowWay) / kSlow + std::max(way - kSlowWay, 0.) / kFast;
}

bool is_motorway(const RouteSegment &segment) {
    const ItemType type = segment.item.type;
    /* a dual carriageway in the open country has petrol stations beside it */
    return type == type_highway_land || type == type_highway_city || type == type_ramp;
}

bool is_town(const RouteSegment &segment) {
    switch (segment.item.type) {
        case type_street_0:
        case type_street_1_city:
        case type_street_2_city:
        case type_street_3_city:
        case type_street_4_city:
        case type_living_street:
        case type_street_service:
            return true;
        default:
            return false;
    }
}

/** @return -1 if a direction is on the left of another one, 1 if it is on the right */
int side_of(double x, double y, double forwardX, double forwardY) {
    const double cross = forwardX * y - forwardY * x;
    return cross > 0 ? -1 : cross < 0 ? 1 : 0;
}

/** On which side all roads lead away at the end of a street */
int exit_side(const RouteSegment &segment) {
    const std::size_t count = segment.coords.size();
    if (count < 2) return 0;
    const Point2i before = segment.coords[count - 2], end = segment.coords[count - 1];
    int ret = 0;
    for (const RouteBranch &branch : segment.branches) {
        if (!branch.isDrivable) continue;
        const double bearing = branch.bearing * std::numbers::pi / 180;
        const int side = side_of(
            std::sin(bearing), std::cos(bearing), static_cast<double>(end.x) - before.x,
            static_cast<double>(end.y) - before.y);
        if (ret != 0 && side != ret) return 0;
        ret = side;
    }
    return ret;
}

/** @brief The closest position on a line */
struct Closest {
    double distance = std::numeric_limits<double>::infinity(); /**< In units of the map */
    double before = 0;                                         /**< The length of the line until there */
    double length = 0;                                         /**< The one of the whole line */
};
Closest closest_on(std::span<const Point2i> line, Point2i place) {
    Closest ret;
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 1; i < line.size(); i++) {
        const double x = line[i - 1].x, y = line[i - 1].y;
        const double dx = line[i].x - x, dy = line[i].y - y, length = std::hypot(dx, dy);
        const double px = place.x - x, py = place.y - y;
        const double part = length > 0 ? std::clamp((px * dx + py * dy) / (length * length), 0., 1.) : 0;
        const double distance = std::hypot(px - part * dx, py - part * dy);
        if (distance < best) {
            best = distance;
            ret.before = ret.length + part * length;
        }
        ret.length += length;
    }
    ret.distance = best;
    return ret;
}

double distance_to(const CoordRect &area, Point2i place) {
    const double x =
        std::max({static_cast<double>(area.left) - place.x, 0., static_cast<double>(place.x) - area.right});
    const double y =
        std::max({static_cast<double>(area.bottom) - place.y, 0., static_cast<double>(place.y) - area.top});
    return std::hypot(x, y);
}

}  // namespace

RouteCorridor::RouteCorridor(std::shared_ptr<const RouteResult> route, const RouteProgress &progress)
    : m_route(std::move(route)) {
    const std::vector<RouteSegment> &segments = m_route->segments;
    m_begin = m_route->totalDistance - progress.remainingDistance;
    for (std::size_t i = progress.segment; i < segments.size(); i++) {
        const RouteSegment &segment = segments[i];
        Piece piece{
            .segment = i,
            .first = m_points.size(),
            .distance = static_cast<double>(segment.distanceTo),
            .length = static_cast<double>(segment.length),
            .time = segment.durationTo / 10.,
            .duration = segment.duration / 10.,
            .leg = segment.legIndex,
            .isMotorway = is_motorway(segment),
            .isTown = is_town(segment),
            .isOneway = (segment.flags & (AF_ONEWAY | AF_ONEWAYREV)) != 0};
        auto point = segment.coords.begin();
        if (i == progress.segment) {
            /* only what is in front of the vehicle */
            const double left = std::max(piece.distance + piece.length - m_begin, 0.);
            const double part = piece.length > 0 ? left / piece.length : 0;
            piece.time += piece.duration * (1 - part);
            piece.duration *= part;
            piece.distance += piece.length - left;
            piece.length = left;
            m_points.push_back(progress.position);
            point += static_cast<std::ptrdiff_t>(std::min(progress.point + 1, segment.coords.size()));
        }
        m_points.insert(m_points.end(), point, segment.coords.end());
        piece.count = m_points.size() - piece.first;
        if (piece.count < 2) {
            m_points.resize(piece.first);
            continue;
        }
        const bool isLast = i + 1 == segments.size() || segments[i + 1].legIndex != segment.legIndex;
        for (const RouteBranch &branch : segment.branches) {
            piece.canLeave |= branch.isDrivable;
            piece.canJoin |= !branch.isDrivable || !branch.isOneway;
        }
        piece.canLeave |= isLast;
        if (piece.isMotorway && piece.isOneway) piece.exitSide = exit_side(segment);
        /* the ramp ends there */
        if (piece.isMotorway && !isLast) {
            const bool endsMotorway = !is_motorway(segments[i + 1]);
            piece.canLeave |= endsMotorway;
            piece.canJoin |= endsMotorway;
        }
        m_pieces.push_back(piece);
    }

    if (m_pieces.empty()) return;
    const auto ahead = std::ranges::upper_bound(m_pieces, m_begin + kDirection, {}, &Piece::distance);
    const Piece &direction = *std::prev(ahead);
    m_ahead = m_points[direction.first + direction.count - 1];

    for (std::size_t i = 0; i < m_pieces.size(); i++) {
        const Piece &piece = m_pieces[i];
        if (m_parts.empty() || piece.distance + piece.length - m_pieces[m_parts.back().first].distance > kPartLength)
            m_parts.push_back({.first = i, .end = i, .area = CoordRect::at(m_points[piece.first])});
        Part &part = m_parts.back();
        part.end = i + 1;
        for (std::size_t j = 0; j < piece.count; j++) part.area.extend(m_points[piece.first + j]);
    }
}

std::vector<CoordRect> RouteCorridor::areas() const {
    std::vector<CoordRect> ret;
    /* a long street of a motorway would be a large square */
    constexpr double max_step = 4000;
    const auto add = [&](CoordRect area, double width) {
        const double scale = m_route->pro == projection_mg ? mercator_scale(area.top) : 1;
        const int units = static_cast<int>(std::ceil(width * scale));
        ret.push_back({area.left - units, area.bottom - units, area.right + units, area.top + units});
    };
    for (const Part &part : m_parts) {
        const std::span pieces = std::span(m_pieces).subspan(part.first, part.end - part.first);
        const double width = std::ranges::all_of(pieces, &Piece::isTown) ? kWidthInTown : kWidth;
        if (std::max(part.area.width(), part.area.height()) <= max_step) {
            add(part.area, width);
            continue;
        }
        for (const Piece &piece : pieces) {
            for (std::size_t i = 1; i < piece.count; i++) {
                const Point2i a = m_points[piece.first + i - 1], b = m_points[piece.first + i];
                const double length = std::hypot(static_cast<double>(b.x) - a.x, static_cast<double>(b.y) - a.y);
                const int steps = std::max(static_cast<int>(std::ceil(length / max_step)), 1);
                const auto at = [&](int step) {
                    const double part = static_cast<double>(step) / steps;
                    return Point2i{
                        static_cast<int>(std::lround(a.x + (static_cast<double>(b.x) - a.x) * part)),
                        static_cast<int>(std::lround(a.y + (static_cast<double>(b.y) - a.y) * part))};
                };
                for (int step = 0; step < steps; step++) {
                    CoordRect area = CoordRect::at(at(step));
                    area.extend(at(step + 1));
                    add(area, width);
                }
            }
        }
    }
    return ret;
}

bool RouteCorridor::isBehind(Point2i place, double nearest, double beside) const {
    const double ahead = nearest - m_begin;
    /* the route doesn't get any closer to it */
    if (ahead < 1) return true;
    /* it leads around a corner first, or the road is bent */
    if (ahead > beside / 2) return false;
    const Point2i vehicle = m_points.front();
    const double x = static_cast<double>(m_ahead.x) - vehicle.x, y = static_cast<double>(m_ahead.y) - vehicle.y;
    return x * (static_cast<double>(place.x) - vehicle.x) + y * (static_cast<double>(place.y) - vehicle.y) < 0;
}

std::optional<RouteCorridor::Spot> RouteCorridor::find(Point2i place) const {
    if (m_pieces.empty()) return std::nullopt;
    const double scale = m_route->pro == projection_mg ? mercator_scale(place.y) : 1;
    struct Way {
        double cost = std::numeric_limits<double>::infinity();
        double distance = 0;
        double beside = 0; /**< From there to the place in a straight line, in meters */
    };
    /* in each leg the driver has to come back before its end */
    struct Leg {
        int number = 0;
        Way leave, comeBack;             /**< The best ones of all streets */
        Way nearestLeave, nearestReturn; /**< Where the route is closest to the place, if that isn't a motorway */
        double beside = std::numeric_limits<double>::infinity(), nearest = 0;
        double cost() const { return leave.cost + comeBack.cost; }
    };
    std::vector<Leg> legs;
    bool isInside = false;
    for (const Part &part : m_parts) {
        if (distance_to(part.area, place) > kReach * scale) continue;
        for (std::size_t i = part.first; i < part.end; i++) {
            const Piece &piece = m_pieces[i];
            const std::span<const Point2i> line = std::span(m_points).subspan(piece.first, piece.count);
            const Closest closest = closest_on(line, place);
            const double beside = closest.distance / scale;
            if (beside > kReach) continue;
            if (legs.empty() || legs.back().number != piece.leg) legs.push_back({.number = piece.leg});
            Leg &leg = legs.back();
            const double ratio = closest.length > 0 ? closest.before / closest.length : 0;
            const double distance = piece.distance + ratio * piece.length;
            isInside |= beside <= (piece.isTown ? kWidthInTown : kWidth);
            const bool isNearest = beside < leg.beside;
            if (isNearest) {
                leg.beside = beside;
                leg.nearest = distance;
                leg.nearestLeave = leg.nearestReturn = {};
            }
            const auto use = [&](double cost, double at, double time, double way, bool canLeave, bool canJoin) {
                if (canLeave && time + cost < leg.leave.cost) leg.leave = {time + cost, at, way};
                if (canJoin && cost - time < leg.comeBack.cost) leg.comeBack = {cost - time, at, way};
            };
            if (!piece.isMotorway) {
                double cost = beside > kAtStreet ? time_beside(beside) + kTurn : kTurn / 2;
                if (piece.isOneway) cost += kOtherCarriageway / 2;
                const double time = piece.time + ratio * piece.duration;
                use(cost, distance, time, beside, true, true);
                if (isNearest) {
                    leg.nearestLeave = {time + cost, distance, beside};
                    leg.nearestReturn = {cost - time, distance, beside};
                }
            }
            if (piece.isMotorway && (piece.canLeave || piece.canJoin)) {
                const Point2i end = line.back();
                const double way =
                    std::hypot(static_cast<double>(end.x) - place.x, static_cast<double>(end.y) - place.y) / scale;
                const Point2i before = line[line.size() - 2];
                const int side = side_of(
                    static_cast<double>(place.x) - end.x, static_cast<double>(place.y) - end.y,
                    static_cast<double>(end.x) - before.x, static_cast<double>(end.y) - before.y);
                const double other = piece.exitSide != 0 && side == -piece.exitSide ? kOtherSide : 0;
                use(time_beside(way) + kTurn / 2 + other / 2, piece.distance + piece.length,
                    piece.time + piece.duration, way, piece.canLeave, piece.canJoin);
            }
        }
    }
    if (!isInside) return std::nullopt;
    for (Leg &leg : legs) {
        if (!std::isfinite(leg.nearestLeave.cost)) continue;
        leg.leave = leg.nearestLeave;
        leg.comeBack = leg.nearestReturn;
    }
    const auto best = std::ranges::min_element(legs, {}, &Leg::cost);
    /* a motorway without any junction that is known */
    if (best == legs.end() || !std::isfinite(best->cost())) return std::nullopt;
    const double now = m_pieces.front().time;
    return Spot{
        .beside = best->beside,
        .nearest = best->nearest,
        .leave = best->leave.distance,
        .comeBack = best->comeBack.distance,
        .place = best->leave.distance + best->leave.beside,
        .detour = std::max(best->cost(), 0.),
        .arrival = best->leave.cost - now,
        .leg = best->number,
        .isBehind = isBehind(place, best->nearest, best->beside)};
}

std::pair<double, double> RouteCorridor::leg(int number) const {
    const auto pieces = std::ranges::equal_range(m_pieces, number, {}, &Piece::leg);
    if (pieces.empty()) return {end(), end()};
    return {pieces.front().distance, pieces.back().distance + pieces.back().length};
}

RouteCorridor::Point RouteCorridor::pointAt(double distance, int leg) const {
    const auto pieces = std::ranges::equal_range(m_pieces, leg, {}, &Piece::leg);
    if (pieces.empty()) return {};
    const auto pointOn = [&](const Piece &piece, double part) {
        const std::span<const Point2i> line = std::span(m_points).subspan(piece.first, piece.count);
        double length = 0;
        for (std::size_t i = 1; i < line.size(); i++)
            length += std::hypot(
                static_cast<double>(line[i].x) - line[i - 1].x, static_cast<double>(line[i].y) - line[i - 1].y);
        Point2i point = part < 1 ? line.front() : line.back();
        double left = part * length;
        for (std::size_t i = 1; i < line.size() && part > 0 && part < 1; i++) {
            const double dx = static_cast<double>(line[i].x) - line[i - 1].x;
            const double dy = static_cast<double>(line[i].y) - line[i - 1].y, step = std::hypot(dx, dy);
            if (left > step) {
                left -= step;
                continue;
            }
            const double ratio = step > 0 ? left / step : 0;
            point = {
                static_cast<int>(std::lround(line[i - 1].x + ratio * dx)),
                static_cast<int>(std::lround(line[i - 1].y + ratio * dy))};
            break;
        }
        const RouteSegment &segment = m_route->segments[piece.segment];
        return Point{
            .distance = piece.distance + part * piece.length,
            .time = piece.time + part * piece.duration,
            .segment = piece.segment,
            .position = {
                .point = point, .street = segment.item, .streetDirection = segment.direction, .certain = true}};
    };
    if (distance <= pieces.front().distance) return pointOn(pieces.front(), 0);
    if (distance >= pieces.back().distance + pieces.back().length) return pointOn(pieces.back(), 1);
    const auto next = std::ranges::upper_bound(pieces, distance, {}, &Piece::distance);
    const auto piece = next == pieces.begin() ? next : std::prev(next);
    return pointOn(*piece, 0.5);
}
