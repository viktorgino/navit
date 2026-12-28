#include "core/given_way_routing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <utility>

#include "core/geometry.h"
#include "core/graph_routing.h"
#include "core/package_routing.h"

namespace {

/** How far a street may be from the given way, in meters. A recorded position can be wrong by some meters, and the line
 * of a street is in its middle. */
constexpr double kTolerance = 35;
/** The distance of the places where the ways are compared, in meters */
constexpr double kStep = 10;
/** A shorter part isn't worth another search, in meters. The way turns round there, or leaves the streets. */
constexpr double kShortest = 25;
/** How much of a street that leads somewhere else is used at least, in meters */
constexpr double kShortestPart = 200;
/** A street is only used between two lines if it is longer */
constexpr double kShortestStreet = 150;
/** A piece ends so far before a junction, in meters. The next one could begin with another street there, and nobody
 * would tell the driver what to do. */
constexpr int kBeforeJunction = 20;
/** How far away the end of the next piece is after one that didn't fit, in meters. It grows as long as they fit. */
constexpr double kNextPiece = 1000;
constexpr double kGrowth = 4;
/** How long the parts of the line are where there are no streets, in meters, before they are looked for again */
constexpr double kFirstLine = 40, kLongestLine = 160;
/** The next stop can be farther behind the streets, in meters, and so many times more after each part without one. The
 * lines between a few points in a file can be a hundred kilometers long. */
constexpr double kLongestSearch = 1280, kNextLine = 1.5;
/** How exactly the border of a map is found, in meters */
constexpr double kCoverStep = 50;
/** The search has to end some time, also if somebody has made a way that fits to nothing */
constexpr int kMaxSearches = 5000;
/** A straight line gets a new segment after so many meters, so that positions on it are found quickly */
constexpr double kLineSegment = 1000;
/** Where there is no street, in km/h */
constexpr int kLineSpeed = 15, kLineSpeedOnFoot = 5;
/** Where the vehicle could get back to the way, in meters from the nearest place on it */
constexpr std::array kJoins{0., 100., 300., 1000., 3000., 8000.};
/** For turning around where the way is reached in the wrong direction, in tenths of a second */
constexpr int kTurnAround = 600;
/** In degrees, a smaller bend from a street to a line needs no instruction, see find_maneuvers() */
constexpr int kTurnOff = 45;
/** For the direction of a line in meters. The next point of it can be wrong. */
constexpr double kDirection = 20;

bool is_canceled(const std::atomic<bool> *canceled) { return canceled && canceled->load(std::memory_order_relaxed); }

bool is_line(const RouteSegment &segment) { return segment.item.map == MapId::None; }

/** The point of a line in a distance from its start, and the index of the next point */
std::pair<Point2i, std::size_t> point_at(projection pro, std::span<const Point2i> line, double distance) {
    for (std::size_t i = 1; i < line.size(); i++) {
        const double length = map_distance(pro, line[i - 1], line[i]);
        if (length > 0 && distance < length) {
            const double part = std::max(distance, 0.) / length;
            const Point2i a = line[i - 1], b = line[i];
            return {
                {a.x + static_cast<int>(std::lround(part * (b.x - a.x))),
                 a.y + static_cast<int>(std::lround(part * (b.y - a.y)))},
                i};
        }
        distance -= length;
    }
    return {line.back(), line.size() - 1};
}

/** Leave out a part of a segment: what is before a distance in meters, or what comes after it */
void cut(RouteSegment &segment, projection pro, double distance, bool keepsBegin) {
    const auto [point, next] = point_at(pro, segment.coords, distance);
    PointList line;
    if (keepsBegin) {
        line.assign(segment.coords.begin(), segment.coords.begin() + static_cast<std::ptrdiff_t>(next));
        if (line.size() < 2 || line.back() != point) line.push_back(point);
        segment.branches.clear();
    }
    else {
        line.push_back(point);
        for (std::size_t i = next; i < segment.coords.size(); i++) {
            if (line.size() < 2 || line.back() != segment.coords[i]) line.push_back(segment.coords[i]);
        }
        if (line.size() < 2) line.push_back(segment.coords.back());
    }
    segment.coords = std::move(line);
    const double part =
        segment.length > 0 ? std::clamp(polyline_length(pro, segment.coords) / segment.length, 0., 1.) : 1;
    segment.length = static_cast<int>(std::lround(segment.length * part));
    segment.delay = static_cast<int>(segment.delay * part);
    segment.duration = travel_time(segment.length, segment.speed, segment.delay);
    segment.routeCost = static_cast<int>(segment.routeCost * part);
}

/** Leave out the segments before one, or the ones after it */
void keep(RouteResult &route, std::size_t first, std::size_t end) {
    const auto shift = [&](auto &list, auto member) {
        std::erase_if(list, [&](const auto &it) { return it.*member < first || it.*member >= end; });
        for (auto &it : list) it.*member -= first;
    };
    shift(route.roundabouts, &RouteRoundabout::firstSegment);
    shift(route.closures, &RouteClosure::segment);
    shift(route.signs, &RouteSign::segment);
    shift(route.lanes, &RouteLanes::segment);
    route.segments.erase(route.segments.begin() + static_cast<std::ptrdiff_t>(end), route.segments.end());
    route.segments.erase(route.segments.begin(), route.segments.begin() + static_cast<std::ptrdiff_t>(first));
}

/** Add another route behind one. A street that was divided between them becomes one segment again. */
void append(RouteResult &route, RouteResult next, int leg) {
    for (Map &map : next.maps) {
        if (!find_map(route.maps, map.id())) route.maps.push_back(std::move(map));
    }
    route.cost += next.cost;
    if (next.segments.empty()) return;
    for (RouteSegment &segment : next.segments) segment.legIndex += leg;
    std::size_t offset = route.segments.size();
    if (offset > 0) {
        RouteSegment &last = route.segments.back();
        const RouteSegment &first = next.segments.front();
        const bool isSame = !is_line(last) && last.item == first.item && last.direction == first.direction &&
                            last.legIndex == first.legIndex && (last.givenTo >= 0) == (first.givenTo >= 0) &&
                            map_distance(route.pro, last.coords.back(), first.coords.front()) < 3;
        if (isSame) {
            offset--;
            last.coords.insert(last.coords.end(), first.coords.begin() + 1, first.coords.end());
            last.length += first.length;
            last.delay += first.delay;
            last.duration = travel_time(last.length, last.speed, last.delay);
            last.routeCost += first.routeCost;
            last.givenTo = first.givenTo;
            last.branches = first.branches;
        }
    }
    const bool isJoined = offset < route.segments.size();
    const auto add = [&](auto &list, auto &added, auto member) {
        for (auto &it : added) {
            it.*member += offset;
            /* the sign and the hours are those of the whole street */
            if (isJoined && it.*member == offset && std::ranges::count(list, offset, member)) continue;
            list.push_back(std::move(it));
        }
    };
    add(route.roundabouts, next.roundabouts, &RouteRoundabout::firstSegment);
    add(route.closures, next.closures, &RouteClosure::segment);
    add(route.signs, next.signs, &RouteSign::segment);
    add(route.lanes, next.lanes, &RouteLanes::segment);
    route.segments.insert(
        route.segments.end(), std::make_move_iterator(next.segments.begin() + (isJoined ? 1 : 0)),
        std::make_move_iterator(next.segments.end()));
}

void set_line(RouteSegment &segment, projection pro, PointList line) {
    segment.coords = std::move(line);
    segment.length = static_cast<int>(std::lround(polyline_length(pro, segment.coords)));
    segment.duration = segment.routeCost = travel_time(segment.length, segment.speed, 0);
}

/**
 * @brief Find where the vehicle turns off from a street into a line, or back into a street
 *
 * The line begins some meters beside the place where the way has left the street, or it has gone along the street for
 * some meters already. The map has no junction there, but the driver has to turn, so there is one for find_maneuvers()
 * afterwards.
 *
 * @param street Index into RouteResult::segments
 * @param line The one before or after it
 */
void tell_turn(RouteResult &route, std::size_t street, std::size_t line) {
    const bool isLeaving = line > street;
    const ItemType type = route.segments[street].item.type;
    /* it is easier in the direction away from the street */
    PointList coords = route.segments[line].coords;
    if (!isLeaving) std::ranges::reverse(coords);
    const PointList &road = route.segments[street].coords;
    const int ahead = isLeaving ? bearing_at_end(road) : bearing_at_begin(road) + 180;
    const double length = polyline_length(route.pro, coords);

    double at = 0;
    for (std::size_t i = 0; i + 1 < coords.size() && at <= kLongestLine; i++) {
        if (i > 0) at += map_distance(route.pro, coords[i - 1], coords[i]);
        const auto [next, rest] = point_at(route.pro, coords, at + kDirection);
        const int before =
            at >= kDirection ? bearing(point_at(route.pro, coords, at - kDirection).first, coords[i]) : ahead;
        if (next == coords[i] || std::abs(normalize_angle(bearing(coords[i], next) - before)) < kTurnOff) continue;
        /* The others within these meters are left out, only the direction counts there */
        PointList after_bend{coords[i], next};
        after_bend.insert(after_bend.end(), coords.begin() + static_cast<std::ptrdiff_t>(rest), coords.end());
        after_bend.erase(std::unique(after_bend.begin(), after_bend.end()), after_bend.end());
        if (after_bend.size() < 2) return;
        PointList before_bend(coords.begin(), coords.begin() + static_cast<std::ptrdiff_t>(i) + 1);
        const float end = route.segments[line].givenTo;
        const float begin = line > 0 ? route.segments[line - 1].givenTo : end - static_cast<float>(length);
        const auto part = static_cast<float>(length > 0 ? at / length : 0);
        const std::vector<RouteBranch> branch{{.type = type, .bearing = before}};
        if (!isLeaving) std::ranges::reverse(after_bend), std::ranges::reverse(before_bend);
        if (before_bend.size() < 2) {
            set_line(route.segments[line], route.pro, std::move(after_bend));
            route.segments[std::min(line, street)].branches = branch;
            return;
        }
        RouteSegment added = route.segments[line];
        set_line(added, route.pro, isLeaving ? std::move(before_bend) : std::move(after_bend));
        set_line(route.segments[line], route.pro, isLeaving ? std::move(after_bend) : std::move(before_bend));
        added.branches = branch;
        added.givenTo = begin + (isLeaving ? part : 1 - part) * (end - begin);
        route.segments.insert(route.segments.begin() + static_cast<std::ptrdiff_t>(line), std::move(added));
        const auto shift = [&](auto &list, auto member) {
            for (auto &it : list) it.*member += it.*member >= line ? 1 : 0;
        };
        shift(route.roundabouts, &RouteRoundabout::firstSegment);
        shift(route.closures, &RouteClosure::segment);
        shift(route.signs, &RouteSign::segment);
        shift(route.lanes, &RouteLanes::segment);
        return;
    }
}

/** Compares a route with a part of a given way, and tells how far they are the same */
class Comparison {
   public:
    /** Two places at the same time, in meters from the start of each of them */
    struct Pair {
        double route, way;
    };

    Comparison(const RouteResult &route, const GivenWay &way, double from, double to) {
        double length = 0, next = 0;
        for (const RouteSegment &segment : route.segments) {
            for (std::size_t i = 1; i < segment.coords.size(); i++) {
                const Point2i a = segment.coords[i - 1], b = segment.coords[i];
                const double part = map_distance(route.pro, a, b);
                for (; next < length + part; next += kStep) {
                    const double at = (next - length) / part;
                    m_places.push_back(
                        {{a.x + static_cast<int>(at * (b.x - a.x)), a.y + static_cast<int>(at * (b.y - a.y))}, next});
                }
                length += part;
            }
        }
        if (!route.segments.empty() && !route.segments.back().coords.empty())
            m_places.push_back({route.segments.back().coords.back(), length});
        compare(route.pro, way, from, to);
    }

    bool isSame() const { return m_isSame; }
    /** Up to where they are the same. Empty if they aren't even at the start. */
    const std::vector<Pair> &pairs() const { return m_pairs; }
    double wayAt(double route) const {
        const auto next = std::ranges::partition_point(m_pairs, [&](const Pair &pair) { return pair.route < route; });
        return next == m_pairs.end() ? m_pairs.back().way : next->way;
    }

   private:
    struct Place {
        Point2i point;
        double at;
    };
    std::vector<Place> m_places;
    std::vector<Pair> m_pairs;
    bool m_isSame = false;

    /**
     * Both are gone along at the same time, and nobody goes back. They are the same if there is a way to do that so
     * that the two places are never far from each other. So it isn't enough that the lines are close to each other: a
     * way that leads to a viewpoint and back isn't the same as one that passes the turn-off.
     */
    void compare(projection pro, const GivenWay &way, double from, double to) {
        const auto count = static_cast<std::size_t>(std::ceil(std::max(to - from, 0.) / kStep)) + 1;
        const auto at = [&](std::size_t i) { return std::min(from + static_cast<double>(i) * kStep, to); };
        std::vector<Point2i> points; /* it often ends early, so they are only made when they are needed */
        const auto distance = [&](Point2i place, std::size_t i) {
            while (points.size() <= i)
                points.push_back(convert_projection(way.at(at(points.size())), projection_mg, pro));
            return map_distance(pro, place, points[i]);
        };
        /* the places on the given way that can be reached, from `first` on */
        std::vector<char> reached{1}, next;
        std::size_t first = 0;
        for (const Place &place : m_places) {
            next.clear();
            double nearest = std::numeric_limits<double>::infinity();
            double best = 0;
            bool isBefore = false; /* the one before it was reached at the same time */
            for (std::size_t i = first; i < count; i++) {
                const std::size_t j = i - first;
                const bool wasReached =
                    (j < reached.size() && reached[j]) || (j > 0 && j - 1 < reached.size() && reached[j - 1]);
                if (j > reached.size() && !isBefore) break;
                const double there = wasReached || isBefore ? distance(place.point, i) : kTolerance + 1;
                isBefore = there <= kTolerance;
                next.push_back(isBefore ? 1 : 0);
                if (isBefore && there < nearest) nearest = there, best = at(i);
            }
            const auto begin = std::ranges::find(next, 1);
            if (begin == next.end()) return;
            first += static_cast<std::size_t>(begin - next.begin());
            reached.assign(begin, next.end());
            while (!reached.back()) reached.pop_back();
            if (!m_pairs.empty()) best = std::max(best, m_pairs.back().way);
            m_pairs.push_back({place.at, best});
        }
        m_isSame = !m_pairs.empty() && first + reached.size() == count;
        if (m_isSame) m_pairs.back().way = to;
    }
};

/** Finds the streets that a given way uses */
class Matcher {
   public:
    Matcher(
        const std::shared_ptr<RoutingBackend> &backend, const RouteRequest &request, const GivenWay &way,
        const std::atomic<bool> *canceled)
        : m_backend(backend), m_request(request), m_way(way), m_canceled(canceled) {
        /* only the vehicle counts, not what the driver wants and what the traffic is like */
        m_request.options = {};
        m_request.penalties.clear();
        m_request.waypoints.assign(1, {});
        m_route.pro = m_request.pro;
        const auto fastest =
            std::ranges::max_element(m_request.profile.roads, {}, [](const auto &road) { return road.second.speed; });
        if (fastest != m_request.profile.roads.end() && fastest->second.speed > 2 * kLineSpeed)
            m_lineSpeed = kLineSpeed;
    }

    /** All of the way from a distance on. Nothing if it was canceled. */
    std::optional<RouteResult> match(double from) {
        const double end = m_way.length();
        double at = from, reach = end - from, line = kFirstLine;
        Point2i start = placeAt(at);
        while (at < end - 1) {
            double target = std::min(end, at + reach);
            bool isFound = false;
            while (!isFound && m_searches < kMaxSearches) {
                std::optional<RouteResult> piece = search(start, target);
                if (is_canceled(m_canceled)) return std::nullopt;
                double same = at;
                if (piece) {
                    const Comparison comparison(*piece, m_way, at, target);
                    if (!comparison.pairs().empty()) {
                        same = comparison.pairs().back().way;
                        setPlaces(*piece, comparison);
                        const double before = at;
                        if (comparison.isSame()) {
                            if (target < end) shorten(*piece, std::numeric_limits<double>::infinity());
                        }
                        /* the driver would only find out that he had to turn off after the junction */
                        else if (
                            !shorten(*piece, comparison.pairs().back().route - 2 * kTolerance) ||
                            piece->segments.back().givenTo < at + kShortestPart)
                            piece.reset();
                        /* a street that the line only crosses is close to it for some meters, too */
                        const bool wasLine = !m_route.segments.empty() && is_line(m_route.segments.back());
                        if (piece && wasLine && target < end &&
                            (piece->segments.empty() || piece->segments.back().givenTo < at + kShortestStreet))
                            piece.reset();
                        if (piece && !piece->segments.empty() && piece->segments.back().givenTo > at + 1) {
                            isFound = true;
                            at = comparison.isSame() && target >= end ? end : piece->segments.back().givenTo;
                            start = piece->segments.back().coords.back();
                            reach = comparison.isSame() ? kGrowth * (at - before) : kNextPiece;
                            reach = std::max(reach, kNextPiece / 2);
                            addStreets(std::move(*piece));
                        }
                    }
                }
                if (isFound) break;
                const double next = same + (target - same) / 2;
                if (next - at < kShortest || target - next < 1) break;
                target = next;
            }
            if (isFound) {
                line = kFirstLine;
                continue;
            }
            const double next = m_searches < kMaxSearches ? std::min(end, at + line) : end;
            addLine(at, next);
            at = next;
            start = placeAt(at);
            line = std::min(2 * line, kLongestLine);
            reach = 2 * kLongestLine;
        }
        /* It isn't left because of a street that will be closed later, so nobody has to look for another way then. The
         * driver is told about the ones that are closed now. */
        std::erase_if(m_route.closures, [](const RouteClosure &it) { return !it.closure.active; });
        for (std::size_t i = m_route.segments.size(); i-- > 1;) {
            const bool isLine = is_line(m_route.segments[i]);
            if (isLine != is_line(m_route.segments[i - 1])) tell_turn(m_route, isLine ? i - 1 : i, isLine ? i : i - 1);
        }
        m_route.status = RouteStatus::Done;
        return std::move(m_route);
    }

    /** See find_stops_on_way() */
    PointList stops() {
        PointList ret;
        const double end = m_way.length();
        double at = 0, line = kLongestLine;
        while (at < end - 1 && !is_canceled(m_canceled)) {
            double target = end;
            bool isFound = false;
            /* the search for the whole rest takes much longer, so first it has to be a street at all */
            const bool hasStreet = line == kLongestLine || isOnStreet(at);
            while (hasStreet && !isFound && m_searches < kMaxSearches && !is_canceled(m_canceled)) {
                std::optional<RouteResult> piece = search(placeAt(at), target);
                double same = at;
                if (piece) {
                    const Comparison comparison(*piece, m_way, at, target);
                    if (!comparison.pairs().empty()) same = comparison.pairs().back().way;
                    if (comparison.isSame()) {
                        setPlaces(*piece, comparison);
                        /* not at a junction, the place could be on another street there */
                        if (target < end && shorten(*piece, std::numeric_limits<double>::infinity()) &&
                            piece->segments.back().givenTo > at + kShortest)
                            target = piece->segments.back().givenTo;
                        isFound = true;
                        break;
                    }
                }
                const double next = same + (target - same) / 2;
                if (next - at < kShortest || target - next < 1) break;
                target = next;
            }
            /* nobody can stay on it where there is no street, but behind that */
            if (!isFound) target = std::min(end, at + line);
            line = isFound ? kLongestLine : std::min(kNextLine * line, kLongestSearch);
            /* The streets of a map lead out of its area, but a stop there gets no route. The user hasn't chosen it, so
             * it is a place before that, or none until the way is back in the area. */
            const std::optional<double> stop = isFound && target < end ? lastCovered(at + kShortest, target) : target;
            at = stop.value_or(target);
            if (stop && (isFound || at >= end)) ret.push_back(m_way.at(at));
        }
        if (ret.empty() || ret.back() != m_way.at(end)) ret.push_back(m_way.at(end));
        return ret;
    }

   private:
    std::shared_ptr<RoutingBackend> m_backend;
    RouteRequest m_request;
    const GivenWay &m_way;
    const std::atomic<bool> *m_canceled;
    RouteResult m_route;
    int m_searches = 0;
    int m_lineSpeed = kLineSpeedOnFoot;

    Point2i placeAt(double distance) const {
        return convert_projection(m_way.at(distance), projection_mg, m_request.pro);
    }

    /** Whether the way uses the streets for some meters after a distance, and doesn't only cross one */
    bool isOnStreet(double at) {
        const double target = std::min(m_way.length(), at + 2 * kLongestLine);
        const std::optional<RouteResult> piece = search(placeAt(at), target);
        if (!piece) return false;
        const Comparison comparison(*piece, m_way, at, target);
        return !comparison.pairs().empty() && comparison.pairs().back().way >= at + kShortestStreet;
    }

    /** The last place between two distances where a stop can be */
    std::optional<double> lastCovered(double from, double to) const {
        for (double at = to; at >= from; at -= kCoverStep) {
            const GeoCoord place = to_geo(projection_mg, m_way.at(at));
            if (m_backend->covers(std::span(&place, 1))) return at;
        }
        return std::nullopt;
    }

    std::optional<RouteResult> search(Point2i start, double target) {
        ++m_searches;
        if (!m_backend) {
            m_searches = kMaxSearches;
            return std::nullopt;
        }
        /* the vehicle isn't there yet, so its street doesn't matter */
        m_request.start = {.point = start};
        m_request.waypoints.front() = {.point = placeAt(target), .pro = m_request.pro};
        RoutingBackend::Answer answer = m_backend->calculate({.request = m_request}, m_canceled);
        if (answer.route.status != RouteStatus::Done || answer.route.segments.empty()) return std::nullopt;
        if (is_line(answer.route.segments.front())) {
            /* the vehicle needs no streets */
            m_searches = kMaxSearches;
            return std::nullopt;
        }
        return std::move(answer.route);
    }

    /** Set where each segment ends on the given way */
    static void setPlaces(RouteResult &piece, const Comparison &comparison) {
        double length = 0;
        for (RouteSegment &segment : piece.segments) {
            length += polyline_length(piece.pro, segment.coords);
            segment.givenTo = static_cast<float>(comparison.wayAt(length));
        }
    }

    /**
     * Let a piece end on a street and not at a junction, before a distance in meters
     *
     * @return Whether there is something left
     */
    static bool shorten(RouteResult &piece, double before) {
        std::vector<double> ends;
        double length = 0;
        for (const RouteSegment &segment : piece.segments)
            ends.push_back(length += polyline_length(piece.pro, segment.coords));
        for (std::size_t i = ends.size(); i-- > 0;) {
            RouteSegment &segment = piece.segments[i];
            if (ends[i] > before || segment.length < 2 * kBeforeJunction || segment.isRoundabout()) continue;
            const double begin = i > 0 ? ends[i - 1] : 0;
            const float last =
                i > 0 ? piece.segments[i - 1].givenTo : segment.givenTo - static_cast<float>(segment.length);
            const double part = 1 - kBeforeJunction / (ends[i] - begin);
            segment.givenTo = std::max(last + static_cast<float>(part) * (segment.givenTo - last), last);
            cut(segment, piece.pro, ends[i] - begin - kBeforeJunction, true);
            std::erase_if(piece.lanes, [&](const RouteLanes &lanes) { return lanes.segment == i; });
            keep(piece, 0, i + 1);
            return true;
        }
        /* only short ones, the whole piece is as good as a part of it */
        return before == std::numeric_limits<double>::infinity();
    }

    void addStreets(RouteResult piece) {
        if (!m_route.segments.empty() && is_line(m_route.segments.back())) {
            /* the line ends beside the street */
            RouteSegment &last = m_route.segments.back();
            const Point2i begin = piece.segments.front().coords.front();
            if (last.coords.back() != begin) {
                last.length += static_cast<int>(map_distance(m_route.pro, last.coords.back(), begin));
                last.coords.push_back(begin);
                last.duration = last.routeCost = travel_time(last.length, last.speed, 0);
            }
        }
        append(m_route, std::move(piece), 0);
    }

    void addLine(double from, double to) {
        for (double begin = from; begin < to;) {
            const bool goesOn = !m_route.segments.empty() && is_line(m_route.segments.back()) &&
                                m_route.segments.back().length < kLineSegment;
            const double end = std::min(to, begin + kLineSegment);
            PointList line = m_way.part(begin, end);
            for (Point2i &point : line) point = convert_projection(point, projection_mg, m_route.pro);
            if (goesOn) {
                RouteSegment &last = m_route.segments.back();
                for (const Point2i &point : line) {
                    if (point != last.coords.back()) last.coords.push_back(point);
                }
            }
            else {
                RouteSegment segment;
                if (!m_route.segments.empty() && m_route.segments.back().coords.back() != line.front())
                    segment.coords.push_back(m_route.segments.back().coords.back());
                segment.coords.insert(segment.coords.end(), line.begin(), line.end());
                segment.speed = m_lineSpeed;
                m_route.segments.push_back(std::move(segment));
            }
            RouteSegment &last = m_route.segments.back();
            last.length = static_cast<int>(std::lround(polyline_length(m_route.pro, last.coords)));
            last.duration = last.routeCost = travel_time(last.length, last.speed, 0);
            last.givenTo = static_cast<float>(end);
            begin = end;
        }
    }
};

/** What was found for a given way. It is only calculated once as long as the maps and the destinations are the same. */
class KeptWay : public RoutingBackend::Kept {
   public:
    KeptWay(std::shared_ptr<const GivenWay> way, double from, RouteResult route)
        : m_way(std::move(way)), m_from(from), m_route(std::move(route)) {}

    /** What the driver wants to avoid doesn't matter on it */
    bool fits(const RouteOptions &, const RouteOptions &) const override { return true; }

    /** The part from a distance on, nothing if it isn't known */
    std::optional<RouteResult> from(const std::shared_ptr<const GivenWay> &way, double distance, projection pro) const {
        if (way != m_way || distance < m_from || pro != m_route.pro) return std::nullopt;
        return from(m_route, m_from, distance);
    }

    static RouteResult from(const RouteResult &route, double begin, double distance) {
        const auto first = std::ranges::partition_point(
            route.segments, [&](const RouteSegment &segment) { return segment.givenTo <= distance; });
        RouteResult ret = route;
        if (first == route.segments.end()) {
            if (!ret.segments.empty()) keep(ret, ret.segments.size() - 1, ret.segments.size());
            return ret;
        }
        const auto index = static_cast<std::size_t>(first - route.segments.begin());
        if (index > 0) begin = route.segments[index - 1].givenTo;
        keep(ret, index, ret.segments.size());
        RouteSegment &segment = ret.segments.front();
        const double part = std::clamp((distance - begin) / std::max(segment.givenTo - begin, 1.), 0., 1.);
        if (part > 0) cut(segment, ret.pro, part * polyline_length(ret.pro, segment.coords), false);
        return ret;
    }

   private:
    std::shared_ptr<const GivenWay> m_way;
    double m_from;
    RouteResult m_route;
};

int64_t duration(const RouteResult &route) {
    int64_t ret = 0;
    for (const RouteSegment &segment : route.segments) ret += segment.duration;
    return ret;
}

RouteResult straight_to(projection pro, Point2i from, Point2i to, int speed) {
    RouteResult ret;
    ret.pro = pro;
    RouteSegment segment;
    segment.coords = {from, to};
    segment.length = static_cast<int>(std::lround(map_distance(pro, from, to)));
    segment.speed = speed;
    segment.duration = segment.routeCost = travel_time(segment.length, speed, 0);
    ret.segments.push_back(std::move(segment));
    return ret;
}

/** Whether a vehicle at the start of a route has to turn around, to the best of what is known */
bool starts_reverse(const RoutePosition &vehicle, const RouteResult &route) {
    if (!vehicle.heading || (!vehicle.street && !vehicle.lostStreet) || route.segments.empty()) return false;
    const RouteSegment &first = route.segments.front();
    if (vehicle.street == first.item && vehicle.streetDirection) return vehicle.streetDirection != first.direction;
    return std::abs(normalize_angle(*vehicle.heading - bearing_at_begin(first.coords))) > 120;
}

}  // namespace

bool has_given_way(const std::vector<RouteWaypoint> &waypoints) {
    return std::ranges::any_of(waypoints, [](const RouteWaypoint &waypoint) { return waypoint.way != nullptr; });
}

RoutingBackend::Answer calculate_with_given_ways(
    const std::shared_ptr<RoutingBackend> &backend, const RoutingBackend::Task &task,
    const std::atomic<bool> *canceled) {
    const RouteRequest &request = task.request;
    const auto *const kept = dynamic_cast<const KeptWay *>(task.kept.get());
    RoutingBackend::Answer ret;
    RouteResult &route = ret.route;
    route.pro = request.pro;
    route.startPos = request.start.point;
    route.waypoints = request.waypoints;
    route.options = request.options;
    route.status = RouteStatus::NotFound;
    const auto fail = [&](const QString &error = {}) {
        route.segments.clear();
        route.roundabouts.clear();
        route.closures.clear();
        route.signs.clear();
        route.lanes.clear();
        route.error = error;
        return std::move(ret);
    };

    RoutePosition position = request.start;
    for (std::size_t leg = 0; leg < request.waypoints.size();) {
        const std::shared_ptr<const GivenWay> &way = request.waypoints[leg].way;
        RouteRequest part = request;
        part.start = position;
        if (!way) {
            /* the ones up to the next given way are as always */
            const auto begin = request.waypoints.begin() + static_cast<std::ptrdiff_t>(leg);
            const auto end = std::find_if(
                begin, request.waypoints.end(), [](const RouteWaypoint &waypoint) { return waypoint.way != nullptr; });
            part.waypoints.assign(begin, end);
            if (!backend) return fail();
            RouteResult next = backend->calculate({.request = std::move(part)}, canceled).route;
            if (is_canceled(canceled) || next.status != RouteStatus::Done || next.segments.empty())
                return fail(next.error);
            if (leg == 0) route.startReverse = next.startReverse;
            append(route, std::move(next), static_cast<int>(leg));
            leg = static_cast<std::size_t>(end - request.waypoints.begin());
            position = {.point = route.segments.back().coords.back()};
            continue;
        }

        const Point2i place = convert_projection(position.point, request.pro, projection_mg);
        const GivenWay::Near nearest = way->whereToJoin(place);
        std::optional<RouteResult> rest;
        if (kept) rest = kept->from(way, nearest.at, request.pro);
        if (!rest) {
            rest = Matcher(backend, request, *way, canceled).match(nearest.at);
            if (!rest) return fail();
            /* a trip hardly ever has two of them */
            if (!ret.kept) ret.kept = std::make_shared<const KeptWay>(way, nearest.at, *rest);
        }
        else if (!ret.kept) {
            ret.kept = task.kept;
        }
        if (rest->segments.empty()) return fail();

        std::optional<RouteResult> best;
        double bestJoin = nearest.at;
        const double away = map_distance(request.pro, position.point, rest->segments.front().coords.front());
        if (away > kTolerance) {
            int64_t lowest = std::numeric_limits<int64_t>::max();
            const auto offer = [&](RouteResult candidate, double join, int64_t cost) {
                /* the way that is left out is not lost time, but the driver wants to see it */
                cost += static_cast<int64_t>(join - nearest.at) / 10;
                if (cost >= lowest) return;
                lowest = cost;
                best = std::move(candidate);
                bestJoin = join;
            };
            for (const double ahead : kJoins) {
                const double join = nearest.at + ahead;
                if (!backend || (ahead > 0 && join >= way->length() - 1)) break;
                /* what is before a later place would be left out without a word */
                if (best && !nearest.has_begun) break;
                const RouteResult after = KeptWay::from(*rest, nearest.at, join);
                const RouteSegment &first = after.segments.front();
                part.waypoints.assign(1, {.point = first.coords.front(), .pro = request.pro});
                RouteResult found = backend->calculate({.request = part}, canceled).route;
                if (is_canceled(canceled)) return fail();
                if (found.status != RouteStatus::Done || found.segments.empty()) continue;
                if (is_line(found.segments.front())) break;
                const Point2i end = found.segments.back().coords.back();
                const double before = map_distance(request.pro, position.point, found.segments.front().coords.front());
                const double gap = map_distance(request.pro, end, first.coords.front());
                int64_t cost = duration(found) + travel_time(static_cast<int>(before + gap), kLineSpeedOnFoot, 0);
                const int bend = bearing_at_begin(first.coords) - bearing_at_end(found.segments.back().coords);
                if (std::abs(normalize_angle(bend)) > 120) cost += kTurnAround;
                if (found.startReverse) cost += request.profile.turn_around_penalty;
                if (gap > 3) {
                    RouteResult line = straight_to(request.pro, end, first.coords.front(), kLineSpeedOnFoot);
                    append(found, std::move(line), 0);
                }
                offer(std::move(found), join, cost);
            }
            /* across the fields only if there is no other way, or if the vehicle is there already */
            const bool isOffStreets = (!position.street && !position.lostStreet) || is_line(rest->segments.front());
            if (!best || isOffStreets) {
                RouteResult line =
                    straight_to(request.pro, position.point, rest->segments.front().coords.front(), kLineSpeedOnFoot);
                const int64_t cost = duration(line);
                offer(std::move(line), nearest.at, cost);
            }
        }
        if (leg == 0) route.startReverse = best ? best->startReverse : starts_reverse(position, *rest);
        if (best) append(route, std::move(*best), static_cast<int>(leg));
        if (bestJoin > nearest.at) rest = KeptWay::from(*rest, nearest.at, bestJoin);
        append(route, std::move(*rest), static_cast<int>(leg));
        position = {.point = route.segments.back().coords.back()};
        leg++;
    }
    route.cost = 0;
    for (const RouteSegment &segment : route.segments) route.cost += segment.routeCost;
    route.finalize();
    route.status = RouteStatus::Done;
    return ret;
}

PointList find_stops_on_way(
    const std::shared_ptr<RoutingBackend> &backend, const RouteRequest &request, const GivenWay &way, std::size_t most,
    const std::atomic<bool> *canceled) {
    PointList all = Matcher(backend, request, way, canceled).stops();
    if (all.size() <= most || most == 0) return all;
    /* the same number between them, and always the end */
    PointList ret;
    for (std::size_t i = 1; i <= most; i++) ret.push_back(all[i * all.size() / most - 1]);
    return ret;
}

std::shared_ptr<RoutingBackend> find_backend(
    const MapCollection &maps, const VehicleProfile &profile, std::span<const GeoCoord> places) {
    for (std::shared_ptr<RoutingBackend> &backend : PackageRouting::of(maps)) {
        if (backend->hasProfile(profile) && backend->covers(places)) return std::move(backend);
    }
    std::vector<Map> streets = maps.maps(MapUse::Route);
    return streets.empty() ? nullptr : std::make_shared<GraphRouting>(std::move(streets));
}
