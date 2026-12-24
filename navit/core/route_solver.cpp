#include "core/route_solver.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <span>
#include <utility>

#include "core/geometry.h"
#include "core/street_flags.h"
#include "core/water_areas.h"

namespace {

/** The cost of a street that can't be used. The sum of two of them still fits. */
constexpr int kInf = std::numeric_limits<int>::max() / 4;
constexpr uint32_t kNone = std::numeric_limits<uint32_t>::max();
/** Who wants to avoid these streets doesn't want to go to a place on them. The closest street of a house beside a
 * motorway isn't the one that leads to it. */
constexpr RoadKinds kNoDestinations = RoadKind::Toll | RoadKind::Motorway | RoadKind::Ferry;
/** How much farther away from the destination another street can be then, in meters */
constexpr double kOtherStreetDistance = 100;
/** What a place isn't moved to if its own street isn't connected. Nobody gets from there to the place. */
constexpr RoadKinds kNotInstead = RoadKind::Motorway | RoadKind::Ferry;
/** The vehicle really is where the route starts, so another place is moved instead if it isn't much farther */
constexpr int kStartFactor = 2;
/** In degrees, a vehicle that drives into a more different direction than its street is on a crossing one */
constexpr double kStreetAngle = 60;
/** How much farther away from the vehicle another street can be if the vehicle drives along that one, in meters. Two
 * maps of different days don't have a street at exactly the same place. */
constexpr double kOtherStartDistance = 10;

/** Whether the size, the weight and the goods of the vehicle are allowed */
bool fits(const VehicleProfile &profile, const RouteGraph::EdgeData &edge) {
    if ((edge.flags & AF_DANGEROUS_GOODS) && (profile.dangerous_goods & edge.dangerousGoods)) return false;
    if ((edge.flags & AF_SIZE_OR_WEIGHT_LIMIT) && edge.sizeWeight) {
        const auto &sw = *edge.sizeWeight;
        if (sw.width != -1 && profile.width != -1 && profile.width > sw.width) return false;
        if (sw.height != -1 && profile.height != -1 && profile.height > sw.height) return false;
        if (sw.length != -1 && profile.length != -1 && profile.length > sw.length) return false;
        if (sw.weight != -1 && profile.weight != -1 && profile.weight > sw.weight) return false;
        if (sw.axleWeight != -1 && profile.axle_weight != -1 && profile.axle_weight > sw.axleWeight) return false;
    }
    return true;
}

/** The line of a street in its direction */
std::span<const Point2i> line(const RouteGraph &graph, const RouteGraph::EdgeData &edge) {
    return {graph.coordPool.data() + edge.coordOffset, edge.coordCount};
}

/** A place on the line of a street */
struct Place {
    int segment = 0;
    Point2i point{};
};

/** The way along a street, `from` one place or its end `to` another one or the other end. It has at least two points.
 */
PointList way_along(
    std::span<const Point2i> street, int direction, const std::optional<Place> &from, const std::optional<Place> &to) {
    PointList ret;
    const auto add = [&](Point2i p) {
        if (!from || ret.empty() || ret.back() != p) ret.push_back(p);
    };
    const int size = static_cast<int>(street.size());
    if (from) add(from->point);
    if (direction > 0) {
        for (int i = from ? from->segment + 1 : 0; i <= (to ? to->segment : size - 1); ++i) add(street[i]);
    }
    else {
        for (int i = from ? from->segment : size - 1; i >= (to ? to->segment + 1 : 0); --i) add(street[i]);
    }
    if (to && (ret.empty() || ret.back() != to->point)) ret.push_back(to->point);
    if (ret.size() == 1) ret.push_back(ret.front());
    return ret;
}

/** The state of the graph when a node is entered through an edge from another node */
uint32_t enteringStateId(const RouteGraph &graph, uint32_t fromNode, uint32_t toNode, uint32_t edgeIdx) {
    if (!graph.hasRestrictions(toNode)) return toNode;
    const uint32_t begin = graph.edgeOffsets[toNode];
    const uint32_t end = graph.edgeOffsets[toNode + 1];
    for (uint32_t i = begin; i < end; ++i) {
        if (graph.halfEdges[i].edgeIdx == edgeIdx && graph.halfEdges[i].toNode == fromNode) {
            return graph.restrictedStateBase[toNode] + (i - begin);
        }
    }
    return toNode;
}

}  // namespace

RouteSolver::RouteSolver(std::shared_ptr<const RouteGraph> graph, RouteRequest request)
    : m_graph(std::move(graph)), m_request(std::move(request)) {
    m_penalties.reserve(m_request.penalties.size());
    for (const RouteTrafficPenalty &p : m_request.penalties) {
        Penalties &penalties = m_penalties[p.item];
        if (p.direction >= 0 && !penalties.forward) penalties.forward = &p;
        if (p.direction <= 0 && !penalties.reverse) penalties.reverse = &p;
    }
    for (const auto &[type, road] : m_request.profile.roads) m_max_speed = std::max(m_max_speed, road.route_weight);

    m_vehicle = m_request.start;
    /* it can be one of a map package that isn't used for this route */
    if (m_vehicle.street && !find_map(m_graph->maps, m_vehicle.street->map)) {
        m_vehicle.street.reset();
        m_vehicle.streetDirection = 0;
        m_vehicle.lostStreet = true;
    }
}

const RouteTrafficPenalty *RouteSolver::penalty(const ItemRef &item, int direction) const {
    if (m_penalties.empty()) return nullptr;
    const auto it = m_penalties.find(item);
    if (it == m_penalties.end()) return nullptr;
    return direction > 0 ? it->second.forward : it->second.reverse;
}

/** The speed for the cost in km/h, 0 if the street can't be used. What the driver wants to avoid isn't slower, see
 * RouteOptions::costFactor(). */
int RouteSolver::weightSpeed(const RouteGraph::EdgeData &edge, int direction) const {
    const VehicleProfile &profile = m_request.profile;
    if (!profile.allows(edge.flags, direction > 0)) return 0;
    const RouteTrafficPenalty *traffic = penalty(edge.item, direction);
    if (traffic && traffic->closed) return 0;
    const RoadProfile *road = profile.road(edge.item.type);
    if (!road || road->route_weight <= 0 || !fits(profile, edge)) return 0;

    int speed = road->route_weight;
    if ((edge.flags & AF_SPEED_LIMIT) && edge.maxspeed > 0) speed = std::min(speed, edge.maxspeed);
    if (traffic && traffic->maxspeed > 0) speed = std::min(speed, traffic->maxspeed);
    return speed;
}

/** The speed for the expected time in km/h, only for streets that can be used */
int RouteSolver::travelSpeed(const RouteGraph::EdgeData &edge, int direction) const {
    const RoadProfile *road = m_request.profile.road(edge.item.type);
    const RouteTrafficPenalty *traffic = penalty(edge.item, direction);
    int speed = road->speed > 0 ? road->speed : road->route_weight;
    if ((edge.flags & AF_SPEED_LIMIT) && edge.maxspeed > 0) speed = std::min(speed, edge.maxspeed);
    if (traffic && traffic->maxspeed > 0) speed = std::min(speed, traffic->maxspeed);
    return speed;
}

/** Never less than the time for the length with the highest RoadProfile::route_weight, because the search relies on
 * it */
int RouteSolver::cost(const RouteGraph::EdgeData &edge, int length, int direction) const {
    const int speed = weightSpeed(edge, direction);
    if (speed <= 0) return kInf;
    const RouteTrafficPenalty *traffic = penalty(edge.item, direction);
    int64_t ret = travel_time(length, speed, traffic ? traffic->delay : 0);
    /* the delay isn't increased, the traffic is bad enough */
    if (const int factor = m_request.options.costFactor(edge.item.type, edge.flags); factor > 1)
        ret += int64_t{travel_time(length, speed, 0)} * (factor - 1);
    if (edge.flags & AF_THROUGH_TRAFFIC_LIMIT) ret += m_request.profile.through_traffic_penalty;
    return static_cast<int>(std::min<int64_t>(ret, kInf - 1));
}

/** The cost for the current calculation */
int RouteSolver::searchCost(uint32_t index, int length, int direction) const {
    const int ret = cost(m_graph->edges[index], length, direction);
    if (m_extra.empty() || ret >= kInf) return ret;
    const ExtraCost &extra = m_extra[index];
    return static_cast<int>(std::min<int64_t>(ret + int64_t{ret} * extra.percent / 100 + extra.fixed, kInf - 1));
}

const std::optional<RouteSolver::Endpoint> &RouteSolver::endpoint(
    std::size_t index, const std::atomic<bool> *canceled) {
    if (m_endpoints.empty()) {
        const std::vector<Point2i> points = m_request.points();
        for (std::size_t i = 0; i < points.size(); ++i)
            m_endpoints.push_back(i ? findDestination(points[i]) : findStart());
        connectEndpoints(points, canceled);
    }
    return m_endpoints[index];
}

/**
 * The streets that can be used for one place, beginning with the closest one
 *
 * Of the ones with the same connections only the best is a choice.
 */
class RouteSolver::Choices {
   public:
    /**
     * @param first The closest street
     * @param isStart, isEnd Whether nothing leads to this place, or from it
     */
    Choices(
        const RouteSolver &solver, Point2i place, const Endpoint &first, bool isStart, bool isEnd,
        std::array<LargeParts, 2> &known)
        : m_solver(solver), m_place(place), m_isStart(isStart), m_isEnd(isEnd), m_known(known) {
        m_found.push_back(connections(first));
    }

    const std::vector<Choice> &found() const { return m_found; }

    /** Look for more, but not for worse ones than `maxCost`. A place that leads to many streets keeps its own one. */
    void find(double maxCost, const std::atomic<bool> *canceled) {
        if (!m_found.front().to && !m_found.front().from) return;
        if (!std::exchange(m_isCollected, true)) collect();
        for (; m_next < m_others.size() && m_others[m_next].cost <= maxCost; ++m_next) {
            if (canceled && canceled->load(std::memory_order_relaxed)) return;
            const Other &other = m_others[m_next];
            if (std::ranges::any_of(m_found, [&](const Choice &c) { return isInBothParts(c, other.edge); })) continue;
            Choice choice = connections(m_solver.endpointAt(other.edge, other.place));
            const int length = partLength(choice);
            const bool isLarge = length == max_part_length;
            /* nobody has to leave his street for a smaller car park, the other place can be moved */
            if (length < partLength(m_found.front()) || (isLarge && m_hasLarge)) continue;
            if (isAcrossWater(choice.endpoint.projected, canceled)) continue;
            m_hasLarge |= isLarge;
            choice.cost += other.cost;
            m_found.push_back(std::move(choice));
        }
    }

   private:
    struct Other {
        uint32_t edge;
        ClosestPoint place;
        double cost;
    };

    const RouteSolver &m_solver;
    const Point2i m_place;
    const bool m_isStart, m_isEnd;
    std::array<LargeParts, 2> &m_known;
    std::vector<Choice> m_found;
    bool m_hasLarge = false;
    bool m_isCollected = false;
    std::vector<Other> m_others; /**< Sorted by the cost */
    std::size_t m_next = 0;      /**< The first of them that wasn't looked at */
    std::optional<WaterAreas> m_water;

    Choice connections(const Endpoint &endpoint) const {
        Choice ret{.endpoint = endpoint};
        if (!m_isStart) ret.to = m_solver.smallPart(endpoint.edge, -1, m_known[0]);
        if (!m_isEnd) ret.from = m_solver.smallPart(endpoint.edge, 1, m_known[1]);
        /* Otherwise a place would be moved to the next car park instead of the road behind it. All places of a route
         * are on the same part, so each one has a share of this. */
        const double missing = 1 - static_cast<double>(partLength(ret)) / max_part_length;
        ret.cost = max_other_distance * missing / static_cast<double>(m_solver.m_endpoints.size());
        return ret;
    }

    /** Of the smaller one, not more than #max_part_length */
    static int partLength(const Choice &choice) {
        int ret = max_part_length;
        for (const std::optional<Part> *part : {&choice.to, &choice.from}) {
            if (*part) ret = std::min(ret, (*part)->length);
        }
        return ret;
    }

    /** A street that can be reached from another one and leads back to it has the same connections */
    bool isInBothParts(const Choice &choice, uint32_t edge) const {
        return (m_isStart || (choice.to && choice.to->edges.contains(edge))) &&
               (m_isEnd || (choice.from && choice.from->edges.contains(edge)));
    }

    double distance(Point2i p) const { return map_distance(m_solver.m_graph->pro, m_place, p); }

    /** All streets that aren't too far away */
    void collect() {
        const RouteGraph &graph = *m_solver.m_graph;
        const double usual = distance(m_found.front().endpoint.projected);
        const RoadKinds unwanted = m_isStart ? RoadKinds() : m_solver.m_request.options.avoid & kNoDestinations;
        std::optional<Other> closest;
        for (uint32_t i = 0; i < graph.edges.size(); ++i) {
            const RouteGraph::EdgeData &edge = graph.edges[i];
            if (m_solver.weightSpeed(edge, 1) <= 0 && m_solver.weightSpeed(edge, -1) <= 0) continue;
            const std::optional<ClosestPoint> place = closest_point(line(graph, edge), m_place);
            if (!place) continue;
            const double farther = distance(place->point) - usual;
            if (farther > max_other_distance) continue;
            const RoadKinds kinds = road_kinds(edge.item.type, edge.flags);
            Other other{i, *place, std::max(farther, 0.0) * (m_isStart ? kStartFactor : 1)};
            if (kinds & unwanted) other.cost += kOtherStreetDistance;
            if (!closest || place->distance_squared < closest->place.distance_squared) closest = other;
            if (!(kinds & kNotInstead)) m_others.push_back(other);
        }
        /* it was only left out because the driver wants to avoid it, see findDestination() */
        if (closest) {
            const RouteGraph::EdgeData &edge = graph.edges[closest->edge];
            closest->cost += max_other_distance;
            if (road_kinds(edge.item.type, edge.flags) & kNotInstead) m_others.push_back(*closest);
        }
        /* in the same order as findEndpoint() if they are equal */
        std::ranges::stable_sort(m_others, [](const Other &a, const Other &b) {
            return std::pair(a.cost, a.place.distance_squared) < std::pair(b.cost, b.place.distance_squared);
        });
    }

    bool isAcrossWater(Point2i other, const std::atomic<bool> *canceled) {
        const RouteGraph &graph = *m_solver.m_graph;
        const Endpoint &first = m_found.front().endpoint;
        /* the place may be in a building at the water, but a ferry is on it */
        const Point2i from = graph.edges[first.edge].item.type == type_ferry ? m_place : first.projected;
        if (!m_water) {
            CoordRect area = CoordRect::at(m_place);
            area.extend(from);
            for (const Other &street : m_others) area.extend(street.place.point);
            m_water.emplace(graph.maps, area, graph.pro, canceled);
        }
        return m_water->isBetween(from, other);
    }
};

/** Use other streets where it is certain that there is no route otherwise */
void RouteSolver::connectEndpoints(const std::vector<Point2i> &points, const std::atomic<bool> *canceled) {
    if (!std::ranges::all_of(m_endpoints, [](const auto &endpoint) { return endpoint.has_value(); })) return;
    std::array<LargeParts, 2> known;
    std::vector<Choices> places;
    places.reserve(points.size());
    for (std::size_t i = 0; i < points.size(); ++i)
        places.emplace_back(*this, points[i], *m_endpoints[i], i == 0, i + 1 == points.size(), known);
    bool isDone = true;
    for (std::size_t i = 1; i < places.size(); ++i)
        isDone &= isConnected(places[i - 1].found().front(), places[i].found().front());
    if (isDone) return;

    /* the best way to a choice is over one of the place before */
    struct Way {
        double cost;
        std::size_t previous;
    };
    constexpr double none = std::numeric_limits<double>::infinity();
    constexpr double all = max_other_distance * (kStartFactor + 1) + kOtherStreetDistance;
    for (const double maxCost : {max_other_distance / 10, max_other_distance / 3, all}) {
        for (Choices &place : places) place.find(maxCost, canceled);
        if (canceled && canceled->load(std::memory_order_relaxed)) return;
        std::vector<std::vector<Way>> ways(places.size());
        for (const Choice &choice : places.front().found()) ways.front().push_back({choice.cost, 0});
        for (std::size_t i = 1; i < places.size(); ++i) {
            for (const Choice &choice : places[i].found()) {
                Way best{none, 0};
                for (std::size_t k = 0; k < ways[i - 1].size(); ++k) {
                    const double cost = ways[i - 1][k].cost + choice.cost;
                    if (cost < best.cost && isConnected(places[i - 1].found()[k], choice)) best = {cost, k};
                }
                ways[i].push_back(best);
            }
        }
        const auto last = std::ranges::min_element(ways.back(), {}, &Way::cost);
        /* a street that wasn't looked at yet may be better */
        if (last->cost > (maxCost < all ? maxCost : std::numeric_limits<double>::max())) continue;
        auto chosen = static_cast<std::size_t>(std::distance(ways.back().begin(), last));
        for (std::size_t i = places.size(); i-- > 0;) {
            m_endpoints[i] = places[i].found()[chosen].endpoint;
            if (i == 0) m_otherStart = chosen != 0;
            chosen = ways[i][chosen].previous;
        }
        return;
    }
}

bool RouteSolver::isConnected(const Choice &from, const Choice &to) const {
    const Endpoint &a = from.endpoint, &b = to.endpoint;
    if ((!from.from || from.from->edges.contains(b.edge)) && (!to.to || to.to->edges.contains(a.edge))) return true;
    /* without leaving the street */
    const RouteGraph::EdgeData &edge = m_graph->edges[a.edge];
    return a.edge == b.edge && ((a.fromStart <= b.fromStart && weightSpeed(edge, 1) > 0) ||
                                (a.fromStart >= b.fromStart && weightSpeed(edge, -1) > 0));
}

/** Uses the streets and the turn restrictions in the same way as solveLeg() */
std::optional<RouteSolver::Part> RouteSolver::smallPart(uint32_t edge, int way, LargeParts &known) const {
    const RouteGraph &graph = *m_graph;
    Part ret;
    std::vector<Move> open;
    std::unordered_set<uint64_t> found;
    const auto isUsable = [&](Move move) { return weightSpeed(graph.edges[move.edge], move.direction) > 0; };
    /* The closest streets first, they are the ones that are known. Returns `false` if there are too many. */
    std::size_t next = 0;
    const auto follow = [&] {
        for (; next < open.size(); ++next) {
            const Move move = open[next];
            const RouteGraph::EdgeData &street = graph.edges[move.edge];
            const bool toEnd = move.direction * way > 0;
            const uint32_t via = toEnd ? street.endNode : street.startNode;
            const uint32_t behind = toEnd ? street.startNode : street.endNode;
            for (uint32_t i = graph.edgeOffsets[via]; i < graph.edgeOffsets[via + 1]; ++i) {
                const RouteGraph::HalfEdge &half = graph.halfEdges[i];
                const Move other{half.edgeIdx, half.dir * way};
                const uint32_t from = way > 0 ? behind : half.toNode, to = way > 0 ? half.toNode : behind;
                if (!isUsable(other) || !graph.isTurnAllowed(from, via, to)) continue;
                if (known.contains(other.key())) return false;
                if (!found.insert(other.key()).second) continue;
                open.push_back(other);
                /* a ferry is long, but there are no places on it */
                const RouteGraph::EdgeData &data = graph.edges[other.edge];
                if (ret.edges.insert(other.edge).second && data.item.type != type_ferry) ret.length += data.length;
                if (ret.length > max_part_length) return false;
            }
        }
        return true;
    };
    const Move moves[] = {{edge, 1}, {edge, -1}};
    for (const Move &move : moves) {
        if (known.contains(move.key())) return std::nullopt;
    }
    for (const Move &move : moves) {
        if (!isUsable(move)) continue;
        const bool isFirst = open.empty();
        open.push_back(move);
        if (follow()) continue;
        if (isFirst) known.insert(move.key());
        return std::nullopt;
    }
    return ret;
}

/**
 * The street of the vehicle
 *
 * If that isn't known because it is one of other maps, it is a close one that has the direction of the vehicle. The
 * closest one can also be the other side of the road, and at a junction all of its streets are equally close.
 */
std::optional<RouteSolver::Endpoint> RouteSolver::findStart() const {
    if (!m_vehicle.lostStreet || !m_vehicle.heading) return findEndpoint(m_vehicle.point, m_vehicle.street);
    double best = std::numeric_limits<double>::infinity();
    uint32_t found = kNone;
    ClosestPoint place;
    for (uint32_t i = 0; i < m_graph->edges.size(); ++i) {
        const RouteGraph::EdgeData &edge = m_graph->edges[i];
        const bool isForward = weightSpeed(edge, 1) > 0, isReverse = weightSpeed(edge, -1) > 0;
        if (!isForward && !isReverse) continue;
        const std::optional<ClosestPoint> cp = closest_point(line(*m_graph, edge), m_vehicle.point);
        if (!cp) continue;
        const double distance = map_distance(m_graph->pro, m_vehicle.point, cp->point);
        if (distance >= best) continue;
        const double forward = angleTo(edge, cp->segment, *m_vehicle.heading);
        const double angle = std::min({isForward ? forward : 180, isReverse ? 180 - forward : 180, kStreetAngle});
        const double cost = distance + kOtherStartDistance * angle / kStreetAngle;
        if (cost >= best) continue;
        best = cost;
        found = i;
        place = *cp;
    }
    if (found == kNone) return std::nullopt;
    return endpointAt(found, place);
}

/** The closest street, or another one that is nearly as close if the driver wants to avoid it. The start isn't a matter
 * of choice, the vehicle is where it is. */
std::optional<RouteSolver::Endpoint> RouteSolver::findDestination(Point2i target) const {
    const std::optional<Endpoint> closest = findEndpoint(target);
    if (!closest) return closest;
    const RoadKinds unwanted = m_request.options.avoid & kNoDestinations;
    const RouteGraph::EdgeData &edge = m_graph->edges[closest->edge];
    if (!(road_kinds(edge.item.type, edge.flags) & unwanted)) return closest;
    const std::optional<Endpoint> other = findEndpoint(target, std::nullopt, unwanted);
    const auto distance = [&](const Endpoint &e) { return map_distance(m_graph->pro, target, e.projected); };
    return other && distance(*other) <= distance(*closest) + kOtherStreetDistance ? other : closest;
}

/** The closest street that can be used, or the given one if it is in the graph */
std::optional<RouteSolver::Endpoint> RouteSolver::findEndpoint(
    Point2i target, const std::optional<ItemRef> &street, RoadKinds without) const {
    uint32_t found = kNone;
    ClosestPoint closest;
    const auto consider = [&](uint32_t index) {
        const RouteGraph::EdgeData &edge = m_graph->edges[index];
        if (road_kinds(edge.item.type, edge.flags) & without) return;
        if (weightSpeed(edge, 1) <= 0 && weightSpeed(edge, -1) <= 0) return;
        const std::optional<ClosestPoint> cp = closest_point(line(*m_graph, edge), target);
        if (!cp || (found != kNone && cp->distance_squared >= closest.distance_squared)) return;
        found = index;
        closest = *cp;
    };
    const auto count = static_cast<uint32_t>(m_graph->edges.size());
    if (street) {
        for (uint32_t i = 0; i < count; ++i) {
            if (m_graph->edges[i].item == *street) consider(i);
        }
    }
    if (found == kNone) {
        for (uint32_t i = 0; i < count; ++i) consider(i);
    }
    if (found == kNone) return std::nullopt;
    return endpointAt(found, closest);
}

RouteSolver::Endpoint RouteSolver::endpointAt(uint32_t edge, const ClosestPoint &closest) const {
    const std::span<const Point2i> coords = line(*m_graph, m_graph->edges[edge]);
    const auto length = [&](std::size_t begin, std::size_t end) {
        double ret = 0;
        for (std::size_t i = begin; i < end; ++i) ret += map_distance(m_graph->pro, coords[i], coords[i + 1]);
        return ret;
    };
    const auto segment = static_cast<std::size_t>(closest.segment);
    return Endpoint{
        .edge = edge,
        .projected = closest.point,
        .segment = closest.segment,
        .fromStart = static_cast<int>(length(0, segment) + map_distance(m_graph->pro, coords[segment], closest.point)),
        .toEnd = static_cast<int>(
            map_distance(m_graph->pro, closest.point, coords[segment + 1]) + length(segment + 1, coords.size() - 1)),
    };
}

/** The direction of the vehicle on the street where the route starts: 1 = along it, -1 = against it, 0 = unknown */
int RouteSolver::startDirection(const Endpoint &start) const {
    if (!m_vehicle.lostStreet || !m_vehicle.heading) return m_vehicle.streetDirection;
    const double angle = angleTo(m_graph->edges[start.edge], start.segment, *m_vehicle.heading);
    return angle <= kStreetAngle ? 1 : angle >= 180 - kStreetAngle ? -1 : 0;
}

/** Between the direction of a part of a street and another one in degrees, from 0 to 180 */
double RouteSolver::angleTo(const RouteGraph::EdgeData &edge, int segment, int heading) const {
    const std::span<const Point2i> coords = line(*m_graph, edge);
    const auto first = static_cast<std::size_t>(segment);
    return std::abs(std::remainder(heading - bearing(coords[first], coords[first + 1]), 360));
}

RouteSegment RouteSolver::segment(uint32_t index, PointList coords, int length, int direction, int leg) const {
    const RouteGraph::EdgeData &edge = m_graph->edges[index];
    const RouteTrafficPenalty *traffic = penalty(edge.item, direction);
    RouteSegment ret;
    ret.item = edge.item;
    ret.coords = std::move(coords);
    ret.length = length;
    ret.routeCost = cost(edge, length, direction);
    ret.speed = travelSpeed(edge, direction);
    ret.delay = traffic ? traffic->delay : 0;
    ret.duration = travel_time(length, ret.speed, ret.delay);
    ret.speedLimit = edge.maxspeed;
    ret.flags = edge.flags;
    ret.direction = direction;
    ret.legIndex = leg;
    return ret;
}

bool RouteSolver::solveLeg(
    const Endpoint &from, const Endpoint &to, int &direction, int leg, Solution &solution,
    const std::atomic<bool> *canceled) {
    const RouteGraph &graph = *m_graph;
    const RouteGraph::EdgeData &first = graph.edges[from.edge], &last = graph.edges[to.edge];
    const auto turnAround = [&](int dir) {
        return direction != 0 && direction != dir ? m_request.profile.turn_around_penalty : 0;
    };

    int best = kInf;
    /* without leaving the street */
    int directDirection = 0;
    if (from.edge == to.edge) {
        const int length = to.fromStart - from.fromStart;
        for (const int dir : {1, -1}) {
            if (length * dir < 0) continue;
            const int c = searchCost(from.edge, length * dir, dir);
            if (c >= kInf || c + turnAround(dir) >= best) continue;
            best = c + turnAround(dir);
            directDirection = dir;
        }
    }

    m_states.assign(graph.totalStates, {.cost = kInf, .parent = kNone, .edge = kNone});
    m_heap.reset(graph.totalStates);
    const auto remaining = [&](uint32_t node) {
        return m_max_speed > 0
                   ? static_cast<int>(map_distance(graph.pro, graph.nodes[node], to.projected) * 36.0 / m_max_speed)
                   : 0;
    };
    const auto reach = [&](uint32_t node, uint32_t previousNode, int c, const State &how) {
        const uint32_t id = enteringStateId(graph, previousNode, node, how.edge);
        if (c >= m_states[id].cost) return;
        m_states[id] = how;
        m_states[id].cost = c;
        m_heap.pushOrDecrease(id, c + remaining(node));
    };
    const auto leaveStart = [&](uint32_t node, uint32_t previousNode, int length, int8_t dir) {
        const int c = searchCost(from.edge, length, dir);
        if (c < kInf)
            reach(node, previousNode, c + turnAround(dir), {.parent = kNone, .edge = from.edge, .direction = dir});
    };
    leaveStart(first.endNode, first.startNode, from.toEnd, 1);
    leaveStart(first.startNode, first.endNode, from.fromStart, -1);

    const int costFromStart = searchCost(to.edge, to.fromStart, 1);
    const int costFromEnd = searchCost(to.edge, to.toEnd, -1);
    uint32_t lastState = kNone;
    int lastDirection = 0;

    uint32_t iteration = 0;
    while (!m_heap.empty()) {
        if ((++iteration & 1023u) == 0 && canceled && canceled->load(std::memory_order_relaxed)) return false;

        const IndexedMinHeap::Entry top = m_heap.popMin();
        if (top.key >= best) break;
        const uint32_t id = top.id;
        const int current = m_states[id].cost;
        const uint32_t node = graph.stateNode[id], previousNode = graph.statePrevNode[id];
        const bool restricted = graph.hasRestrictions(node) && previousNode != kNone;

        const auto finish = [&](uint32_t at, uint32_t next, int c, int dir) {
            if (node != at || c >= kInf || current + c >= best) return;
            if (restricted && !graph.isTurnAllowed(previousNode, node, next)) return;
            best = current + c;
            lastState = id;
            lastDirection = dir;
        };
        finish(last.startNode, last.endNode, costFromStart, 1);
        finish(last.endNode, last.startNode, costFromEnd, -1);

        for (uint32_t i = graph.edgeOffsets[node]; i < graph.edgeOffsets[node + 1]; ++i) {
            const RouteGraph::HalfEdge &next = graph.halfEdges[i];
            if (restricted && !graph.isTurnAllowed(previousNode, node, next.toNode)) continue;
            const int c = searchCost(next.edgeIdx, graph.edges[next.edgeIdx].length, next.dir);
            if (c >= kInf || current + c >= best) continue;
            reach(next.toNode, node, current + c, {.parent = id, .edge = next.edgeIdx, .direction = next.dir});
        }
    }
    if (best >= kInf) return false;

    const auto add = [&](uint32_t edge, int length, int dir, bool fromStart, bool toEnd) {
        const auto place = [](const Endpoint &e) { return Place{e.segment, e.projected}; };
        PointList coords = way_along(
            line(graph, graph.edges[edge]), dir, fromStart ? std::optional(place(from)) : std::nullopt,
            toEnd ? std::optional(place(to)) : std::nullopt);
        solution.route.segments.push_back(segment(edge, std::move(coords), length, dir, leg));
        solution.route.cost += solution.route.segments.back().routeCost;
        solution.edges.push_back(edge);
    };
    const auto start = [&](int dir) {
        solution.route.cost += turnAround(dir);
        if (leg == 0) solution.route.startReverse = direction != 0 && direction != dir;
    };
    if (lastState == kNone) {
        const int length = std::abs(to.fromStart - from.fromStart);
        start(directDirection);
        add(from.edge, length, directDirection, true, true);
        direction = directDirection;
        return true;
    }

    std::vector<uint32_t> way;
    for (uint32_t id = lastState; id != kNone; id = m_states[id].parent) way.push_back(id);
    const std::size_t begin = solution.edges.size();
    for (auto it = way.rbegin(); it != way.rend(); ++it) {
        const State &state = m_states[*it];
        if (state.parent != kNone) {
            add(state.edge, graph.edges[state.edge].length, state.direction, false, false);
            continue;
        }
        start(state.direction);
        const int length = state.direction > 0 ? from.toEnd : from.fromStart;
        if (length > 0 || way.size() == 1) add(from.edge, length, state.direction, true, false);
    }
    const int length = lastDirection > 0 ? to.fromStart : to.toEnd;
    if (length > 0 || solution.edges.size() == begin) add(to.edge, length, lastDirection, false, true);
    direction = lastDirection;
    return true;
}

RouteSolver::Solution RouteSolver::solve(const std::atomic<bool> *canceled, std::span<const ExtraCost> extra) {
    m_extra = extra;
    const auto isCanceled = [&] { return canceled && canceled->load(std::memory_order_relaxed); };
    Solution ret;
    RouteResult &route = ret.route;
    route.maps = m_graph->maps;
    route.pro = m_graph->pro;
    route.startPos = m_request.start.point;
    route.waypoints = m_request.waypoints;
    route.options = m_request.options;
    if (m_request.waypoints.empty()) return ret;

    const std::size_t legs = m_request.waypoints.size();
    if (m_request.profile.mode == route_mode_offroad) {
        const std::vector<Point2i> points = m_request.points();
        int speed = 5;
        for (const auto &[type, road] : m_request.profile.roads) speed = std::max(speed, road.speed);
        for (std::size_t i = 0; i < legs; ++i) {
            RouteSegment seg;
            seg.coords = {points[i], points[i + 1]};
            seg.length = static_cast<int>(map_distance(route.pro, points[i], points[i + 1]));
            seg.speed = speed;
            seg.duration = seg.routeCost = travel_time(seg.length, speed, 0);
            seg.legIndex = static_cast<int>(i);
            route.cost += seg.routeCost;
            route.segments.push_back(std::move(seg));
        }
    }
    else {
        int direction = 0;
        for (std::size_t leg = 0; leg < legs; ++leg) {
            if (isCanceled()) return ret;
            const std::optional<Endpoint> &from = endpoint(leg, canceled), &to = endpoint(leg + 1, canceled);
            if (leg == 0) {
                /* it isn't known on another street than the one of the vehicle */
                ret.otherStart = m_otherStart;
                if (from && !m_otherStart) direction = startDirection(*from);
            }
            if (!from || !to || !solveLeg(*from, *to, direction, static_cast<int>(leg), ret, canceled)) {
                if (isCanceled()) return ret;
                route.segments.clear();
                route.cost = 0;
                ret.edges.clear();
                route.status = RouteStatus::NotFound;
                return ret;
            }
        }
    }
    route.finalize();
    route.status = RouteStatus::Done;
    return ret;
}
