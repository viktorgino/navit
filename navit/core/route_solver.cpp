#include "core/route_solver.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <utility>

#include "core/geometry.h"
#include "core/street_flags.h"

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

const std::optional<RouteSolver::Endpoint> &RouteSolver::endpoint(std::size_t index) {
    if (m_endpoints.empty()) {
        const std::vector<Point2i> points = m_request.points();
        for (std::size_t i = 0; i < points.size(); ++i)
            m_endpoints.push_back(i ? findDestination(points[i]) : findEndpoint(points[i], m_request.start.street));
        connectEndpoints(points);
    }
    return m_endpoints[index];
}

/** Use other streets where it is certain that there is no route otherwise */
void RouteSolver::connectEndpoints(const std::vector<Point2i> &points) {
    if (!std::ranges::all_of(m_endpoints, [](const auto &endpoint) { return endpoint.has_value(); })) return;
    /* the places before and after another one may be on the same small part, they have to follow it */
    bool changed = true;
    for (std::size_t round = 0; changed && round <= points.size(); ++round) {
        changed = false;
        for (std::size_t i = 0; i < points.size(); ++i) {
            if (isConnected(i, *m_endpoints[i])) continue;
            const std::optional<Endpoint> other = findConnected(i, points[i]);
            if (!other) continue;
            m_endpoints[i] = other;
            m_otherStart |= i == 0;
            changed = true;
        }
    }
}

bool RouteSolver::isConnected(std::size_t index, const Endpoint &endpoint) const {
    const auto leadsTo = [&](const Endpoint &other, int way) {
        const std::optional<Edges> part = smallPart(endpoint.edge, way);
        if (!part || part->contains(other.edge)) return true;
        /* without leaving the street */
        const int length = (other.fromStart - endpoint.fromStart) * way;
        const RouteGraph::EdgeData &edge = m_graph->edges[endpoint.edge];
        return endpoint.edge == other.edge &&
               ((length >= 0 && weightSpeed(edge, 1) > 0) || (length <= 0 && weightSpeed(edge, -1) > 0));
    };
    return (index == 0 || leadsTo(*m_endpoints[index - 1], -1)) &&
           (index + 1 == m_endpoints.size() || leadsTo(*m_endpoints[index + 1], 1));
}

/** Uses the streets and the turn restrictions in the same way as solveLeg() */
std::optional<RouteSolver::Edges> RouteSolver::smallPart(uint32_t edge, int way) const {
    const RouteGraph &graph = *m_graph;
    struct Move {
        uint32_t edge;
        int direction; /**< In which the vehicle drives there, also if the search goes against it */
    };
    Edges ret;
    std::vector<Move> open;
    std::unordered_set<uint64_t> known;
    int length = 0;
    const auto isUsable = [&](Move move) { return weightSpeed(graph.edges[move.edge], move.direction) > 0; };
    for (const int direction : {1, -1}) {
        if (const Move move{edge, direction}; isUsable(move)) open.push_back(move);
    }
    while (!open.empty()) {
        const Move move = open.back();
        open.pop_back();
        const RouteGraph::EdgeData &street = graph.edges[move.edge];
        const bool toEnd = move.direction * way > 0;
        const uint32_t via = toEnd ? street.endNode : street.startNode;
        const uint32_t behind = toEnd ? street.startNode : street.endNode;
        for (uint32_t i = graph.edgeOffsets[via]; i < graph.edgeOffsets[via + 1]; ++i) {
            const RouteGraph::HalfEdge &half = graph.halfEdges[i];
            const Move next{half.edgeIdx, half.dir * way};
            const uint32_t from = way > 0 ? behind : half.toNode, to = way > 0 ? half.toNode : behind;
            if (!isUsable(next) || !graph.isTurnAllowed(from, via, to)) continue;
            if (!known.insert(uint64_t{next.edge} * 2 + (next.direction > 0)).second) continue;
            open.push_back(next);
            /* a ferry is long, but there are no places on it */
            const RouteGraph::EdgeData &other = graph.edges[next.edge];
            if (ret.insert(next.edge).second && other.item.type != type_ferry) length += other.length;
            if (length > max_part_length) return std::nullopt;
        }
    }
    return ret;
}

std::optional<RouteSolver::Endpoint> RouteSolver::findConnected(std::size_t index, Point2i target) const {
    struct Candidate {
        uint32_t edge;
        ClosestPoint place;
    };
    const RoadKinds without = kNotInstead | (index ? m_request.options.avoid & kNoDestinations : RoadKinds());
    const double limit = map_distance(m_graph->pro, target, m_endpoints[index]->projected) + max_other_distance;
    std::vector<Candidate> candidates;
    for (uint32_t i = 0; i < m_graph->edges.size(); ++i) {
        const RouteGraph::EdgeData &edge = m_graph->edges[i];
        if (road_kinds(edge.item.type, edge.flags) & without) continue;
        if (weightSpeed(edge, 1) <= 0 && weightSpeed(edge, -1) <= 0) continue;
        const std::optional<ClosestPoint> place = closest_point(line(*m_graph, edge), target);
        if (!place) continue;
        if (map_distance(m_graph->pro, target, place->point) <= limit) candidates.push_back({i, *place});
    }
    /* in the same order as findEndpoint() */
    std::ranges::stable_sort(candidates, {}, [](const Candidate &c) { return c.place.distance_squared; });
    for (const Candidate &candidate : candidates) {
        const Endpoint ret = endpointAt(candidate.edge, candidate.place);
        if (isConnected(index, ret)) return ret;
    }
    return std::nullopt;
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
        int direction = m_request.start.streetDirection;
        for (std::size_t leg = 0; leg < legs; ++leg) {
            if (isCanceled()) return ret;
            const std::optional<Endpoint> &from = endpoint(leg), &to = endpoint(leg + 1);
            if (leg == 0 && m_otherStart) {
                /* it is the one on the street of the vehicle */
                direction = 0;
                ret.otherStart = true;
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
