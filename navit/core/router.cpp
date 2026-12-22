#include "core/router.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <iterator>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <QMetaObject>

#include "core/geometry.h"
#include "core/indexed_heap.h"
#include "core/logging.h"
#include "core/tracking.h"

#include "core/attribute_type.h"
#include "core/street_flags.h"
#include "core/item_type.h"

namespace {

constexpr int kInf = std::numeric_limits<int>::max() / 4;
/** How far the vehicle has to drive in meters before another route is looked for, if there was none */
constexpr double kRetryDistance = 100.0;
/** Up to this order the maps have the main roads that aren't motorways or similar to them */
constexpr int kMainRoadsOrder = 6;
/** Who wants to avoid these streets doesn't want to go to a place on them. The closest street of a house beside a
 * motorway isn't the one that leads to it. */
constexpr RoadKinds kNoDestinations = RoadKind::Toll | RoadKind::Motorway | RoadKind::Ferry;
/** How much farther away from the destination another street can be then, in meters */
constexpr double kOtherStreetDistance = 100;

struct DepthRule {
    int order = 18;
    int value = 10000;
    bool relative = false;
};

std::vector<DepthRule> parseRouteDepth(const QByteArray &depthSpec) {
    std::vector<DepthRule> rules;
    const QList<QByteArray> parts = depthSpec.split(',');
    for (const QByteArray &part : parts) {
        const QByteArray trimmed = part.trimmed();
        const int colon = trimmed.indexOf(':');
        if (colon <= 0) continue;
        bool okOrder = false;
        const int order = trimmed.left(colon).toInt(&okOrder);
        QByteArray rhs = trimmed.mid(colon + 1);
        const bool relative = rhs.endsWith('%');
        if (relative) rhs.chop(1);
        bool okVal = false;
        const int val = rhs.toInt(&okVal);
        if (okOrder && okVal) rules.push_back({order, val, relative});
    }
    if (rules.empty()) rules.push_back({18, 10000, false});
    return rules;
}

CoordRect expandRect(CoordRect r, int margin) {
    return {r.left - margin, r.bottom - margin, r.right + margin, r.top + margin};
}

std::vector<std::pair<int, CoordRect>> computeQueryAreas(
    const std::vector<Point2i> &points, const VehicleProfile &profile, const RouteOptions &options) {
    std::vector<std::pair<int, CoordRect>> areas;
    if (points.empty()) return areas;

    CoordRect bounds = CoordRect::at(points.front());
    for (std::size_t i = 1; i < points.size(); ++i) bounds.extend(points[i]);
    const int span = std::max(bounds.width(), bounds.height());

    const int minOrder = RouteGraph::hasMoreStreets(options) ? kMainRoadsOrder : 0;
    for (DepthRule rule : parseRouteDepth(profile.route_depth)) {
        rule.order = std::max(rule.order, minOrder);
        if (rule.relative) {
            const int margin = static_cast<int>((static_cast<int64_t>(span) * rule.value) / 100);
            areas.emplace_back(rule.order, expandRect(bounds, margin));
        }
        else {
            for (const Point2i &p : points) areas.emplace_back(rule.order, expandRect(CoordRect::at(p), rule.value));
        }
    }
    return areas;
}

struct EdgeKey {
    uint32_t startNode;
    uint32_t endNode;
    const MapDriver *map;
    int idHi;
    int idLo;

    bool operator==(const EdgeKey &) const = default;
};

struct EdgeKeyHash {
    std::size_t operator()(const EdgeKey &k) const noexcept {
        std::size_t h = std::hash<uint32_t>{}(k.startNode);
        h ^= std::hash<uint32_t>{}(k.endNode) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<const void *>{}(k.map) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(k.idHi) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(k.idLo) + 0x9e3779b9 + (h << 6) + (h >> 2);
        return h;
    }
};

struct SnappedEndpoint {
    uint32_t edgeIdx = 0;
    Point2i projected{};
    int segIdx = 0;       /**< Segment index within edge's coord slice */
    int lenFromStart = 0; /**< Distance in meters from edge startNode to projected */
    int lenToEnd = 0;     /**< Distance in meters from projected to edge endNode */
    double snapDist = 0;  /**< Distance in meters from raw point to projected */
};

/** Finds the penalty of a street without going through all of them. It refers to the list it was made from. */
class PenaltyIndex {
   public:
    explicit PenaltyIndex(const std::vector<RouteTrafficPenalty> &penalties) {
        m_streets.reserve(penalties.size());
        for (const RouteTrafficPenalty &p : penalties) {
            Directions &directions = m_streets[p.item];
            if (p.direction >= 0 && !directions.forward) directions.forward = &p;
            if (p.direction <= 0 && !directions.reverse) directions.reverse = &p;
        }
    }

    const RouteTrafficPenalty *find(const ItemRef &item, int dir) const {
        if (m_streets.empty()) return nullptr;
        const auto it = m_streets.find(item);
        if (it == m_streets.end()) return nullptr;
        return dir > 0 ? it->second.forward : it->second.reverse;
    }

   private:
    struct Directions {
        const RouteTrafficPenalty *forward = nullptr;
        const RouteTrafficPenalty *reverse = nullptr;
    };
    std::unordered_map<ItemRef, Directions, ItemRefHash> m_streets;
};

bool checkAccessRestrictions(const VehicleProfile &profile, const RouteGraph::EdgeData &edge) {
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

/** Never less than the time for the length with the highest RoadProfile::route_weight, because A* relies on it */
int computeEdgeCost(
    const VehicleProfile &profile, const RouteOptions &options, const RouteGraph::EdgeData &edge, int lenMeters,
    int dir, const PenaltyIndex &penalties) {
    if (!profile.allows(edge.flags, dir > 0)) return kInf;
    const RouteTrafficPenalty *pen = penalties.find(edge.item, dir);
    const int speed = Router::segmentWeightSpeed(profile, edge, pen);
    if (speed <= 0) return kInf;
    int cost = travel_time(lenMeters, speed, pen ? pen->delay : 0);
    /* the delay isn't increased, the traffic is bad enough */
    if (const int factor = options.costFactor(edge.item.type, edge.flags); factor > 1)
        cost = static_cast<int>(
            std::min<int64_t>(cost + int64_t{travel_time(lenMeters, speed, 0)} * (factor - 1), kInf - 1));
    if (edge.flags & AF_THROUGH_TRAFFIC_LIMIT) cost += profile.through_traffic_penalty;
    return cost;
}

std::optional<SnappedEndpoint> snapPointToGraph(
    const RouteGraph &graph, Point2i target, const VehicleProfile &profile, const PenaltyIndex &penalties,
    const std::optional<ItemRef> &preferredItem = std::nullopt, RoadKinds without = {}) {
    std::optional<SnappedEndpoint> best;
    int bestDistSq = std::numeric_limits<int>::max();

    const auto considerEdge = [&](uint32_t eIdx) {
        const RouteGraph::EdgeData &edge = graph.edges[eIdx];
        if (road_kinds(edge.item.type, edge.flags) & without) return;
        const bool canFwd = profile.allows(edge.flags, true) &&
                            Router::segmentWeightSpeed(profile, edge, penalties.find(edge.item, 1)) > 0;
        const bool canRev = profile.allows(edge.flags, false) &&
                            Router::segmentWeightSpeed(profile, edge, penalties.find(edge.item, -1)) > 0;
        if (!canFwd && !canRev) return;

        const std::span<const Point2i> coords(graph.coordPool.data() + edge.coordOffset, edge.coordCount);
        const std::optional<ClosestPoint> cp = closest_point(coords, target);
        if (!cp || cp->distance_squared >= bestDistSq) return;

        bestDistSq = cp->distance_squared;
        double dStart = 0.0;
        for (int i = 0; i < cp->segment; ++i) dStart += map_distance(graph.pro, coords[i], coords[i + 1]);
        dStart += map_distance(graph.pro, coords[cp->segment], cp->point);

        double dEnd = map_distance(graph.pro, cp->point, coords[cp->segment + 1]);
        for (std::size_t i = static_cast<std::size_t>(cp->segment) + 1; i + 1 < coords.size(); ++i)
            dEnd += map_distance(graph.pro, coords[i], coords[i + 1]);

        best = SnappedEndpoint{
            .edgeIdx = eIdx,
            .projected = cp->point,
            .segIdx = cp->segment,
            .lenFromStart = static_cast<int>(dStart),
            .lenToEnd = static_cast<int>(dEnd),
            .snapDist = map_distance(graph.pro, target, cp->point),
        };
    };

    if (preferredItem) {
        for (uint32_t i = 0; i < graph.edges.size(); ++i) {
            if (graph.edges[i].item == *preferredItem) considerEdge(i);
        }
        if (best) return best;
    }

    for (uint32_t i = 0; i < graph.edges.size(); ++i) considerEdge(i);
    return best;
}

/** The closest street, or another one that is nearly as close if the driver wants to avoid it. The start isn't a matter
 * of choice, the vehicle is where it is. */
std::optional<SnappedEndpoint> snapDestination(
    const RouteGraph &graph, Point2i target, const RouteRequest &request, const PenaltyIndex &penalties) {
    const auto closest = snapPointToGraph(graph, target, request.profile, penalties);
    const RoadKinds unwanted = request.options.avoid & kNoDestinations;
    if (!closest) return closest;
    const RouteGraph::EdgeData &edge = graph.edges[closest->edgeIdx];
    if (!(road_kinds(edge.item.type, edge.flags) & unwanted)) return closest;
    const auto other = snapPointToGraph(graph, target, request.profile, penalties, std::nullopt, unwanted);
    return other && other->snapDist <= closest->snapDist + kOtherStreetDistance ? other : closest;
}

PointList extractFullEdgeCoords(const RouteGraph &graph, uint32_t edgeIdx, int dir) {
    const RouteGraph::EdgeData &edge = graph.edges[edgeIdx];
    const std::span<const Point2i> src(graph.coordPool.data() + edge.coordOffset, edge.coordCount);
    PointList out;
    out.reserve(src.size());
    if (dir > 0) {
        out.assign(src.begin(), src.end());
    }
    else {
        out.assign(src.rbegin(), src.rend());
    }
    return out;
}

PointList extractPartialFromProjected(const RouteGraph &graph, const SnappedEndpoint &ep, int dir) {
    const RouteGraph::EdgeData &edge = graph.edges[ep.edgeIdx];
    const std::span<const Point2i> src(graph.coordPool.data() + edge.coordOffset, edge.coordCount);
    PointList out;
    out.push_back(ep.projected);
    if (dir > 0) {
        for (std::size_t i = static_cast<std::size_t>(ep.segIdx) + 1; i < src.size(); ++i) {
            if (out.back() != src[i]) out.push_back(src[i]);
        }
    }
    else {
        for (int i = ep.segIdx; i >= 0; --i) {
            if (out.back() != src[i]) out.push_back(src[i]);
        }
    }
    if (out.size() == 1) out.push_back(ep.projected);
    return out;
}

PointList extractPartialToProjected(const RouteGraph &graph, const SnappedEndpoint &ep, int dir) {
    const RouteGraph::EdgeData &edge = graph.edges[ep.edgeIdx];
    const std::span<const Point2i> src(graph.coordPool.data() + edge.coordOffset, edge.coordCount);
    PointList out;
    if (dir > 0) {
        for (int i = 0; i <= ep.segIdx; ++i) out.push_back(src[i]);
    }
    else {
        for (int i = static_cast<int>(src.size()) - 1; i >= ep.segIdx + 1; --i) out.push_back(src[i]);
    }
    if (out.empty() || out.back() != ep.projected) out.push_back(ep.projected);
    if (out.size() == 1) out.push_back(ep.projected);
    return out;
}

PointList extractSameEdgeSlice(
    const RouteGraph &graph, const SnappedEndpoint &from, const SnappedEndpoint &to, int dir) {
    const RouteGraph::EdgeData &edge = graph.edges[from.edgeIdx];
    const std::span<const Point2i> src(graph.coordPool.data() + edge.coordOffset, edge.coordCount);
    PointList out;
    out.push_back(from.projected);
    if (dir > 0) {
        for (int i = from.segIdx + 1; i <= to.segIdx; ++i) {
            if (out.back() != src[i]) out.push_back(src[i]);
        }
    }
    else {
        for (int i = from.segIdx; i >= to.segIdx + 1; --i) {
            if (out.back() != src[i]) out.push_back(src[i]);
        }
    }
    if (out.back() != to.projected) out.push_back(to.projected);
    if (out.size() == 1) out.push_back(to.projected);
    return out;
}

/** Find the state ID when entering node `toNode` via undirected edge `edgeIdx` from `fromNode` */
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

struct LegSolution {
    bool found = false;
    bool startReverse = false;
    std::vector<RouteSegment> segments;
    int endStreetDirection = 0;
};

LegSolution solveLeg(
    const RouteGraph &graph, const SnappedEndpoint &startEp, int startStreetDir, const SnappedEndpoint &dstEp,
    int legIndex, const RouteRequest &request, const PenaltyIndex &penalties, int maxWeightSpeed,
    const std::atomic<bool> *canceled) {
    LegSolution sol;
    const VehicleProfile &profile = request.profile;
    const auto edgeCost = [&](const RouteGraph::EdgeData &edge, int length, int dir) {
        return computeEdgeCost(profile, request.options, edge, length, dir, penalties);
    };
    const RouteGraph::EdgeData &startEdge = graph.edges[startEp.edgeIdx];
    const RouteGraph::EdgeData &dstEdge = graph.edges[dstEp.edgeIdx];

    int bestTotalCost = kInf;
    bool bestIsDirect = false;
    int bestDirectDir = 1;

    // Candidate 0: direct movement along the same edge without leaving it
    if (startEp.edgeIdx == dstEp.edgeIdx) {
        if (dstEp.lenFromStart >= startEp.lenFromStart) {
            const int len = dstEp.lenFromStart - startEp.lenFromStart;
            int cost = edgeCost(startEdge, len, 1);
            if (cost < kInf && startStreetDir == -1) cost += profile.turn_around_penalty;
            if (cost < bestTotalCost) {
                bestTotalCost = cost;
                bestIsDirect = true;
                bestDirectDir = 1;
            }
        }
        if (startEp.lenFromStart >= dstEp.lenFromStart) {
            const int len = startEp.lenFromStart - dstEp.lenFromStart;
            int cost = edgeCost(startEdge, len, -1);
            if (cost < kInf && startStreetDir == 1) cost += profile.turn_around_penalty;
            if (cost < bestTotalCost) {
                bestTotalCost = cost;
                bestIsDirect = true;
                bestDirectDir = -1;
            }
        }
    }

    // A* search from startEp endpoints to dstEp endpoints
    const uint32_t numStates = graph.totalStates;
    std::vector<int> gCost(numStates, kInf);
    std::vector<uint32_t> parentState(numStates, std::numeric_limits<uint32_t>::max());
    std::vector<uint32_t> parentEdge(numStates, std::numeric_limits<uint32_t>::max());
    std::vector<int8_t> parentDir(numStates, 0);
    std::vector<int8_t> initStartDir(numStates, 0);

    IndexedMinHeap heap;
    heap.reset(numStates);

    const Point2i dstPoint = dstEp.projected;
    const auto heuristic = [&](uint32_t node) -> int {
        if (maxWeightSpeed <= 0) return 0;
        const double dist = map_distance(graph.pro, graph.nodes[node], dstPoint);
        return static_cast<int>((dist * 36.0) / maxWeightSpeed);
    };

    const auto seedInitial = [&](uint32_t targetNode, uint32_t prevNode, int len, int8_t dir) {
        int cost = edgeCost(startEdge, len, dir);
        if (cost >= kInf) return;
        if (startStreetDir != 0 && startStreetDir != dir) cost += profile.turn_around_penalty;
        const uint32_t st = enteringStateId(graph, prevNode, targetNode, startEp.edgeIdx);
        if (cost < gCost[st]) {
            gCost[st] = cost;
            parentState[st] = std::numeric_limits<uint32_t>::max();
            parentEdge[st] = startEp.edgeIdx;
            parentDir[st] = dir;
            initStartDir[st] = dir;
            heap.pushOrDecrease(st, cost + heuristic(targetNode));
        }
    };

    // Forward out of start edge -> startEdge.endNode
    seedInitial(startEdge.endNode, startEdge.startNode, startEp.lenToEnd, 1);
    // Reverse out of start edge -> startEdge.startNode
    seedInitial(startEdge.startNode, startEdge.endNode, startEp.lenFromStart, -1);

    // Goal completion costs when arriving at dstEdge.startNode (dir=+1) or dstEdge.endNode (dir=-1)
    const int dstCostFromStart = edgeCost(dstEdge, dstEp.lenFromStart, 1);
    const int dstCostFromEnd = edgeCost(dstEdge, dstEp.lenToEnd, -1);

    uint32_t bestGoalState = std::numeric_limits<uint32_t>::max();
    int8_t bestGoalDir = 1;

    uint32_t iter = 0;
    while (!heap.empty()) {
        if ((++iter & 1023u) == 0 && canceled && canceled->load(std::memory_order_relaxed)) return sol;

        const IndexedMinHeap::Entry top = heap.popMin();
        if (top.key >= bestTotalCost) break;

        const uint32_t st = top.id;
        const int curG = gCost[st];
        if (curG >= bestTotalCost) continue;

        const uint32_t u = graph.stateNode[st];
        const uint32_t prevNode = graph.statePrevNode[st];

        // Check if we can finish directly onto destination edge from node u
        if (u == dstEdge.startNode && dstCostFromStart < kInf) {
            if (!graph.hasRestrictions(u) || prevNode == std::numeric_limits<uint32_t>::max() ||
                graph.isTurnAllowed(prevNode, u, dstEdge.endNode)) {
                const int total = curG + dstCostFromStart;
                if (total < bestTotalCost) {
                    bestTotalCost = total;
                    bestIsDirect = false;
                    bestGoalState = st;
                    bestGoalDir = 1;
                }
            }
        }
        if (u == dstEdge.endNode && dstCostFromEnd < kInf) {
            if (!graph.hasRestrictions(u) || prevNode == std::numeric_limits<uint32_t>::max() ||
                graph.isTurnAllowed(prevNode, u, dstEdge.startNode)) {
                const int total = curG + dstCostFromEnd;
                if (total < bestTotalCost) {
                    bestTotalCost = total;
                    bestIsDirect = false;
                    bestGoalState = st;
                    bestGoalDir = -1;
                }
            }
        }

        // Expand outgoing half-edges from u
        const uint32_t begin = graph.edgeOffsets[u];
        const uint32_t end = graph.edgeOffsets[u + 1];
        const bool restricted = graph.hasRestrictions(u) && prevNode != std::numeric_limits<uint32_t>::max();

        for (uint32_t i = begin; i < end; ++i) {
            const RouteGraph::HalfEdge &he = graph.halfEdges[i];
            if (restricted && !graph.isTurnAllowed(prevNode, u, he.toNode)) continue;

            const RouteGraph::EdgeData &edge = graph.edges[he.edgeIdx];
            const int w = edgeCost(edge, edge.length, he.dir);
            if (w >= kInf) continue;

            const int nextG = curG + w;
            if (nextG >= bestTotalCost) continue;

            const uint32_t nextSt = enteringStateId(graph, u, he.toNode, he.edgeIdx);
            if (nextG < gCost[nextSt]) {
                gCost[nextSt] = nextG;
                parentState[nextSt] = st;
                parentEdge[nextSt] = he.edgeIdx;
                parentDir[nextSt] = he.dir;
                heap.pushOrDecrease(nextSt, nextG + heuristic(he.toNode));
            }
        }
    }

    if (bestTotalCost >= kInf) return sol;
    sol.found = true;

    const auto makeSeg = [&](uint32_t edgeIdx, PointList coords, int len, int dir) {
        const RouteGraph::EdgeData &edge = graph.edges[edgeIdx];
        RouteSegment seg;
        seg.item = edge.item;
        seg.coords = std::move(coords);
        seg.length = len;
        seg.routeCost = edgeCost(edge, len, dir);
        const RouteTrafficPenalty *penalty = penalties.find(edge.item, dir);
        seg.speed = Router::segmentEtaSpeed(profile, edge, penalty);
        seg.delay = penalty ? penalty->delay : 0;
        seg.duration = travel_time(len, seg.speed, seg.delay);
        seg.speedLimit = edge.maxspeed;
        seg.flags = edge.flags;
        seg.direction = dir;
        seg.legIndex = legIndex;
        return seg;
    };

    if (bestIsDirect) {
        const int len = std::abs(dstEp.lenFromStart - startEp.lenFromStart);
        sol.startReverse = (startStreetDir != 0 && startStreetDir != bestDirectDir);
        sol.endStreetDirection = bestDirectDir;
        sol.segments.push_back(
            makeSeg(startEp.edgeIdx, extractSameEdgeSlice(graph, startEp, dstEp, bestDirectDir), len, bestDirectDir));
        return sol;
    }

    // Reconstruct path backwards from bestGoalState
    struct Step {
        uint32_t edgeIdx;
        int8_t dir;
        bool isStart;
    };
    std::vector<Step> revSteps;
    uint32_t cur = bestGoalState;
    while (cur != std::numeric_limits<uint32_t>::max()) {
        const uint32_t p = parentState[cur];
        revSteps.push_back({parentEdge[cur], parentDir[cur], p == std::numeric_limits<uint32_t>::max()});
        cur = p;
    }
    std::reverse(revSteps.begin(), revSteps.end());

    for (const Step &step : revSteps) {
        if (step.isStart) {
            sol.startReverse = (startStreetDir != 0 && startStreetDir != step.dir);
            const int len = step.dir > 0 ? startEp.lenToEnd : startEp.lenFromStart;
            if (len > 0 || revSteps.size() == 1) {
                sol.segments.push_back(
                    makeSeg(step.edgeIdx, extractPartialFromProjected(graph, startEp, step.dir), len, step.dir));
            }
        }
        else {
            const RouteGraph::EdgeData &e = graph.edges[step.edgeIdx];
            sol.segments.push_back(
                makeSeg(step.edgeIdx, extractFullEdgeCoords(graph, step.edgeIdx, step.dir), e.length, step.dir));
        }
    }

    // Final partial segment onto destination edge
    const int dstLen = bestGoalDir > 0 ? dstEp.lenFromStart : dstEp.lenToEnd;
    if (dstLen > 0 || sol.segments.empty()) {
        sol.segments.push_back(
            makeSeg(dstEp.edgeIdx, extractPartialToProjected(graph, dstEp, bestGoalDir), dstLen, bestGoalDir));
    }
    sol.endStreetDirection = bestGoalDir;
    return sol;
}

}  // namespace

// ---- RouteRequest

std::vector<Point2i> RouteRequest::points() const {
    std::vector<Point2i> ret{start.point};
    for (const RouteWaypoint &waypoint : waypoints)
        ret.push_back(waypoint.pro == pro ? waypoint.point : convert_projection(waypoint.point, waypoint.pro, pro));
    return ret;
}

// ---- RouteGraph

bool RouteGraph::hasMoreStreets(const RouteOptions &options) {
    /* there are countries where all motorways have a toll, and the way around the water is often a main road */
    return options.avoid & (RoadKind::Motorway | RoadKind::Toll | RoadKind::Ferry);
}

bool RouteGraph::isTurnAllowed(uint32_t prevNode, uint32_t viaNode, uint32_t nextNode) const {
    const uint32_t begin = restrictionOffsets[viaNode];
    const uint32_t end = restrictionOffsets[viaNode + 1];
    bool hasOnlyForFrom = false;
    bool matchedOnly = false;
    for (uint32_t i = begin; i < end; ++i) {
        const TurnRestriction &r = restrictions[i];
        if (r.fromNode != prevNode) continue;
        if (r.isOnly) {
            hasOnlyForFrom = true;
            if (r.toNode == nextNode) matchedOnly = true;
        }
        else if (r.toNode == nextNode) {
            return false;
        }
    }
    if (hasOnlyForFrom && !matchedOnly) return false;
    return true;
}

void RouteGraph::finalize(const std::vector<std::tuple<uint32_t, uint32_t, uint32_t, bool>> &rawRestrictions) {
    const auto numNodes = static_cast<uint32_t>(nodes.size());

    // Build CSR outgoing adjacency
    edgeOffsets.assign(static_cast<std::size_t>(numNodes) + 1, 0);
    for (const EdgeData &e : edges) {
        edgeOffsets[static_cast<std::size_t>(e.startNode) + 1]++;
        edgeOffsets[static_cast<std::size_t>(e.endNode) + 1]++;
    }
    for (uint32_t i = 0; i < numNodes; ++i) edgeOffsets[i + 1] += edgeOffsets[i];

    halfEdges.resize(edgeOffsets[numNodes]);
    std::vector<uint32_t> writePos = edgeOffsets;
    for (uint32_t eIdx = 0; eIdx < edges.size(); ++eIdx) {
        const EdgeData &e = edges[eIdx];
        halfEdges[writePos[e.startNode]++] = {e.endNode, eIdx, 1};
        halfEdges[writePos[e.endNode]++] = {e.startNode, eIdx, -1};
    }

    // Build CSR turn restrictions per via-node
    restrictionOffsets.assign(static_cast<std::size_t>(numNodes) + 1, 0);
    for (const auto &[from, via, to, isOnly] : rawRestrictions) {
        if (via < numNodes) restrictionOffsets[static_cast<std::size_t>(via) + 1]++;
    }
    for (uint32_t i = 0; i < numNodes; ++i) restrictionOffsets[i + 1] += restrictionOffsets[i];

    restrictions.resize(restrictionOffsets[numNodes]);
    std::vector<uint32_t> rPos = restrictionOffsets;
    for (const auto &[from, via, to, isOnly] : rawRestrictions) {
        if (via < numNodes) restrictions[rPos[via]++] = {from, to, isOnly};
    }

    // Build turn-restriction state lookup tables
    restrictedStateBase.assign(numNodes, std::numeric_limits<uint32_t>::max());
    uint32_t nextState = numNodes;
    for (uint32_t u = 0; u < numNodes; ++u) {
        if (hasRestrictions(u)) {
            restrictedStateBase[u] = nextState;
            nextState += (edgeOffsets[u + 1] - edgeOffsets[u]);
        }
    }
    totalStates = nextState;
    stateNode.resize(totalStates);
    statePrevNode.assign(totalStates, std::numeric_limits<uint32_t>::max());
    for (uint32_t u = 0; u < numNodes; ++u) stateNode[u] = u;
    for (uint32_t u = 0; u < numNodes; ++u) {
        if (!hasRestrictions(u)) continue;
        const uint32_t base = restrictedStateBase[u];
        const uint32_t begin = edgeOffsets[u];
        const uint32_t end = edgeOffsets[u + 1];
        for (uint32_t i = begin; i < end; ++i) {
            const uint32_t st = base + (i - begin);
            stateNode[st] = u;
            statePrevNode[st] = halfEdges[i].toNode;
        }
    }
}

std::shared_ptr<RouteGraph> RouteGraph::build(
    const std::vector<Map> &maps, const RouteRequest &request, const std::atomic<bool> *canceled) {
    const projection pro = request.pro;
    const VehicleProfile &profile = request.profile;
    auto graph = std::make_shared<RouteGraph>();
    graph->pro = pro;

    const auto getOrAddNode = [&](Point2i p) -> uint32_t {
        const uint64_t key = packCoord(p);
        auto [it, inserted] = graph->coordToNode.emplace(key, static_cast<uint32_t>(graph->nodes.size()));
        if (inserted) graph->nodes.push_back(p);
        return it->second;
    };

    std::unordered_set<EdgeKey, EdgeKeyHash> seenEdges;
    std::vector<std::tuple<uint32_t, uint32_t, uint32_t, bool>> rawRestrictions;

    const auto areas = computeQueryAreas(request.points(), profile, request.options);
    for (const auto &[order, area] : areas) {
        if (canceled && canceled->load(std::memory_order_relaxed)) return nullptr;

        for (const Map &m : maps) {
            if (canceled && canceled->load(std::memory_order_relaxed)) return nullptr;
            const projection mapPro = m.projection();
            const CoordRect mapArea = mapPro == pro ? area : convert_area(area, pro, mapPro);

            const std::unique_ptr<ItemReader> reader = m.driver().read(MapSelection{.area = mapArea, .order = order});
            if (!reader) continue;
            MapItem item(*reader, mapPro, pro);

            uint32_t itemCounter = 0;
            for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End;) {
                if ((++itemCounter & 255u) == 0 && canceled && canceled->load(std::memory_order_relaxed))
                    return nullptr;
                if (step == ItemReader::Step::Busy) continue;
                const ItemType type = item.type();

                // Turn restrictions (3-node items: from -> via -> to)
                if (type == type_street_turn_restriction_no || type == type_street_turn_restriction_only) {
                    const std::span<const Point2i> c = item.coords();
                    if (c.size() == 3) {
                        const uint32_t n0 = getOrAddNode(c[0]);
                        const uint32_t n1 = getOrAddNode(c[1]);
                        const uint32_t n2 = getOrAddNode(c[2]);
                        rawRestrictions.emplace_back(n0, n1, n2, type == type_street_turn_restriction_only);
                    }
                    continue;
                }

                // Routable street check
                if (!profile.road(type)) continue;

                int flags = item.number(attr_flags).value_or(type.defaultFlags().value_or(AF_ALL));

                int maxspeed = -1;
                if (flags & AF_SPEED_LIMIT) maxspeed = item.number(attr_maxspeed).value_or(maxspeed);

                int dangerousGoods = 0;
                if (flags & AF_DANGEROUS_GOODS) {
                    if (const std::optional<int> goods = item.number(attr_vehicle_dangerous_goods))
                        dangerousGoods = *goods;
                    else
                        flags &= ~AF_DANGEROUS_GOODS;
                }

                std::optional<SizeWeightLimit> sizeWeight;
                if (flags & AF_SIZE_OR_WEIGHT_LIMIT) {
                    SizeWeightLimit sw;
                    sw.width = item.number(attr_vehicle_width).value_or(sw.width);
                    sw.height = item.number(attr_vehicle_height).value_or(sw.height);
                    sw.length = item.number(attr_vehicle_length).value_or(sw.length);
                    sw.weight = item.number(attr_vehicle_weight).value_or(sw.weight);
                    sw.axleWeight = item.number(attr_vehicle_axle_weight).value_or(sw.axleWeight);
                    sizeWeight = sw;
                }

                const std::span<const Point2i> coords = item.coords();
                if (coords.size() < 2) continue;

                const uint32_t sNode = getOrAddNode(coords.front());
                const uint32_t eNode = getOrAddNode(coords.back());
                const ItemRef &ref = item.ref();
                if (!seenEdges.insert({sNode, eNode, ref.map, ref.id_hi, ref.id_lo}).second) continue;

                double len = 0.0;
                for (std::size_t i = 1; i < coords.size(); ++i) len += map_distance(pro, coords[i - 1], coords[i]);

                EdgeData ed;
                ed.item = ref;
                ed.startNode = sNode;
                ed.endNode = eNode;
                ed.length = static_cast<int>(len);
                ed.flags = flags;
                ed.maxspeed = maxspeed;
                ed.dangerousGoods = dangerousGoods;
                ed.offset = 1;
                ed.sizeWeight = sizeWeight;
                ed.coordOffset = static_cast<uint32_t>(graph->coordPool.size());
                ed.coordCount = static_cast<uint32_t>(coords.size());
                graph->coordPool.insert(graph->coordPool.end(), coords.begin(), coords.end());
                graph->edges.push_back(ed);
            }
        }
    }

    if (canceled && canceled->load(std::memory_order_relaxed)) return nullptr;
    graph->finalize(rawRestrictions);
    return graph;
}

// ---- Router static helpers

int Router::segmentWeightSpeed(
    const VehicleProfile &profile, const RouteGraph::EdgeData &edge, const RouteTrafficPenalty *penalty) {
    if (penalty && penalty->closed) return 0;
    const RoadProfile *rp = profile.road(edge.item.type);
    if (!rp || rp->route_weight <= 0) return 0;
    if (!checkAccessRestrictions(profile, edge)) return 0;

    int speed = rp->route_weight;
    if ((edge.flags & AF_SPEED_LIMIT) && edge.maxspeed > 0 && edge.maxspeed < speed) speed = edge.maxspeed;
    if (penalty && penalty->maxspeed > 0 && penalty->maxspeed < speed) speed = penalty->maxspeed;
    return speed;
}

int Router::segmentEtaSpeed(
    const VehicleProfile &profile, const RouteGraph::EdgeData &edge, const RouteTrafficPenalty *penalty) {
    if (penalty && penalty->closed) return 0;
    const RoadProfile *rp = profile.road(edge.item.type);
    if (!rp) return 0;
    if (!checkAccessRestrictions(profile, edge)) return 0;

    // Upstream ETA model (a99041d64 / b49304ef2 / 8b025920d / 80ae455a4):
    // Use actual vehicle road speed (falling back to route_weight if absent), capped by road & traffic limits.
    int speed = rp->speed > 0 ? rp->speed : rp->route_weight;
    if (speed <= 0) return 0;
    if ((edge.flags & AF_SPEED_LIMIT) && edge.maxspeed > 0 && edge.maxspeed < speed) speed = edge.maxspeed;
    if (penalty && penalty->maxspeed > 0 && penalty->maxspeed < speed) speed = penalty->maxspeed;
    return speed;
}

RouteResult Router::solve(const RouteGraph &graph, const RouteRequest &request, const std::atomic<bool> *canceled) {
    const VehicleProfile &profile = request.profile;
    const std::vector<Point2i> points = request.points();
    RouteResult res;
    res.pro = graph.pro;
    res.startPos = request.start.point;
    res.waypoints = request.waypoints;
    res.options = request.options;

    if (points.size() < 2) {
        res.status = RouteStatus::NoDestination;
        return res;
    }

    // Off-road direct mode
    if (profile.mode == route_mode_offroad) {
        int speed = 5;
        for (const auto &[type, rp] : profile.roads) speed = std::max(speed, rp.speed);
        for (std::size_t i = 0; i + 1 < points.size(); ++i) {
            const int len = static_cast<int>(map_distance(graph.pro, points[i], points[i + 1]));
            RouteSegment seg;
            seg.coords = {points[i], points[i + 1]};
            seg.length = len;
            seg.speed = speed;
            seg.duration = travel_time(len, speed, 0);
            seg.routeCost = seg.duration;
            seg.legIndex = static_cast<int>(i);
            res.segments.push_back(std::move(seg));
        }
        res.finalize();
        res.status = RouteStatus::Done;
        return res;
    }

    if (graph.edges.empty()) {
        res.status = RouteStatus::NotFound;
        return res;
    }

    const PenaltyIndex penaltyIndex(request.penalties);
    int maxWeightSpeed = 0;
    for (const auto &[type, rp] : profile.roads) maxWeightSpeed = std::max(maxWeightSpeed, rp.route_weight);

    std::optional<SnappedEndpoint> curEp =
        snapPointToGraph(graph, points.front(), profile, penaltyIndex, request.start.street);
    if (!curEp) {
        res.status = RouteStatus::NotFound;
        return res;
    }

    int curDir = request.start.streetDirection;
    for (std::size_t legIdx = 0; legIdx + 1 < points.size(); ++legIdx) {
        if (canceled && canceled->load(std::memory_order_relaxed)) return res;

        const std::optional<SnappedEndpoint> dstEp = snapDestination(graph, points[legIdx + 1], request, penaltyIndex);
        if (!dstEp) {
            res.segments.clear();
            res.status = RouteStatus::NotFound;
            return res;
        }

        LegSolution leg = solveLeg(
            graph, *curEp, curDir, *dstEp, static_cast<int>(legIdx), request, penaltyIndex, maxWeightSpeed, canceled);
        if (canceled && canceled->load(std::memory_order_relaxed)) return res;
        if (!leg.found) {
            res.segments.clear();
            res.status = RouteStatus::NotFound;
            return res;
        }
        if (legIdx == 0) res.startReverse = leg.startReverse;

        for (RouteSegment &seg : leg.segments) res.segments.push_back(std::move(seg));
        curEp = dstEp;
        curDir = leg.endStreetDirection;
    }

    res.finalize();
    res.status = RouteStatus::Done;
    return res;
}

// ---- Router instance methods

Router::Router(int destinationDistance, QObject *parent)
    : QObject(parent),
      m_destinationDistance(destinationDistance),
      m_locator(std::make_shared<const RouteLocator>(std::make_shared<const RouteResult>())),
      m_follower(m_locator, {}) {
    m_pool.setMaxThreadCount(1);
}

Router::~Router() {
    cancel();
    m_pool.waitForDone();
}

void Router::setMapSet(MapSet mapset) {
    m_mapset = mapset;
    {
        std::lock_guard lock(m_mutex);
        m_graph.reset();
    }
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Request, true, true);
}

void Router::setProjection(projection pro) {
    if (m_pro == pro) return;
    m_pro = pro;
    {
        std::lock_guard lock(m_mutex);
        m_graph.reset();
    }
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Request, true, true);
}

void Router::setProfile(const VehicleProfile *profile) {
    if (profile)
        m_profile = *profile;
    else
        m_profile.reset();
    {
        std::lock_guard lock(m_mutex);
        m_graph.reset();
    }
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Request, true, true);
}

void Router::setOptions(const RouteOptions &options, bool async) {
    if (m_options == options) return;
    const bool needsMoreStreets = RouteGraph::hasMoreStreets(options) && !RouteGraph::hasMoreStreets(m_options);
    m_options = options;
    if (!m_waypoints.empty() && m_position && m_profile)
        triggerUpdate(Reason::Costs, needsMoreStreets || !hasGraph(), async);
}

void Router::setTrafficPenalties(std::vector<RouteTrafficPenalty> penalties, bool async) {
    if (penalties == m_penalties) return;
    m_penalties = std::move(penalties);
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Costs, false, async);
}

void Router::clearTrafficPenalties(bool async) {
    if (m_penalties.empty()) return;
    m_penalties.clear();
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Costs, false, async);
}

void Router::setPosition(Point2i pos, projection pro, bool async) {
    updatePosition({.point = pro == m_pro ? pos : convert_projection(pos, pro, m_pro), .certain = true}, async);
}

void Router::setPositionFromTracking(const TrackingUpdate &update, bool async) {
    RoutePosition position{
        .point = update.pro == m_pro ? update.snappedMapCoord
                                     : convert_projection(update.snappedMapCoord, update.pro, m_pro),
        .street = update.matchedItem,
        .streetDirection = update.streetDirection,
        .confidence = update.confidence};
    if (update.matchedItem && update.streetDirection)
        position.heading = std::lround(update.matchedDirection) + (update.streetDirection < 0 ? 180 : 0);
    else if (update.speed > 0)
        position.heading = std::lround(update.direction);
    updatePosition(position, async);
}

void Router::updatePosition(const RoutePosition &position, bool async) {
    using enum RouteFollower::State;
    const std::optional<RoutePosition> last = std::exchange(m_position, position);
    if (m_waypoints.empty() || !m_profile) return;

    if (isRunning() && async) {
        /* it is allowed to finish, otherwise there would never be a route if it takes longer than the time between two
         * positions */
        if (m_pending != Reason::Request && m_follower.update(position) == OnRoute) {
            if (m_pending == Reason::LeftRoute) {
                cancel();
                m_pending.reset();
                setStatus(RouteStatus::Done);
            }
            setProgress(m_follower.progress());
            return;
        }
        const bool isElsewhere =
            position.certain ? position.point != m_start.point
                             : last && map_distance(m_pro, last->point, position.point) > RouteFollower::jump_distance;
        if (!isElsewhere) return;
    }
    else {
        const RouteStatus status = state().status;
        if (status == RouteStatus::Done && m_follower.update(position) != Left) {
            setProgress(m_follower.progress());
            return;
        }
        if (status == RouteStatus::NotFound && !position.certain &&
            map_distance(m_pro, m_start.point, position.point) < kRetryDistance)
            return;
    }
    triggerUpdate(Reason::LeftRoute, !hasGraph(), async);
}

void Router::setProgress(const RouteProgress &progress) {
    {
        std::lock_guard lock(m_mutex);
        m_progress = progress;
    }
    emit progressChanged(progress);
}

void Router::setStatus(RouteStatus status) {
    {
        std::lock_guard lock(m_mutex);
        m_status = status;
    }
    emit statusChanged(status);
}

void Router::setDestinations(std::vector<RouteWaypoint> waypoints, bool async) {
    m_waypoints = std::move(waypoints);
    cancel();
    if (m_waypoints.empty()) {
        applyEmptyRoute(RouteStatus::NoDestination);
        return;
    }
    if (!m_position || !m_profile) {
        applyEmptyRoute(RouteStatus::DestinationSet);
        return;
    }
    triggerUpdate(Reason::Request, true, async);
}

void Router::setDestination(const RouteWaypoint &waypoint, bool async) { setDestinations({waypoint}, async); }

void Router::appendDestination(const RouteWaypoint &waypoint, bool async) {
    std::vector<RouteWaypoint> next = m_waypoints;
    next.push_back(waypoint);
    setDestinations(std::move(next), async);
}

void Router::removeWaypoint(bool async) {
    if (m_waypoints.empty()) return;
    std::vector<RouteWaypoint> next = m_waypoints;
    next.erase(next.begin());
    setDestinations(std::move(next), async);
}

void Router::removeNthWaypoint(int index, bool async) {
    if (index < 0 || static_cast<std::size_t>(index) >= m_waypoints.size()) return;
    std::vector<RouteWaypoint> next = m_waypoints;
    next.erase(next.begin() + index);
    setDestinations(std::move(next), async);
}

void Router::cancel() {
    if (m_canceled) m_canceled->store(true, std::memory_order_relaxed);
    m_canceled.reset();
}

void Router::waitForIdle() { m_pool.waitForDone(); }

void Router::computeSync() {
    cancel();
    if (m_waypoints.empty()) {
        applyEmptyRoute(RouteStatus::NoDestination);
        return;
    }
    if (!m_position || !m_profile) {
        applyEmptyRoute(RouteStatus::DestinationSet);
        return;
    }

    const RouteRequest request = makeRequest();
    const std::shared_ptr<const RouteGraph> g = RouteGraph::build(m_mapset.maps(MapUse::Route), request);
    if (!g) {
        applyEmptyRoute(RouteStatus::NotFound);
        return;
    }
    applyRoute(prepare(solve(*g, request), g.get()), g);
}

RouteRequest Router::makeRequest() {
    m_start = *m_position;
    return {
        .pro = m_pro,
        .start = m_start,
        .waypoints = m_waypoints,
        .profile = *m_profile,
        .options = m_options,
        .penalties = m_penalties};
}

void Router::triggerUpdate(Reason reason, bool rebuildGraph, bool async) {
    m_pending = std::max(m_pending.value_or(reason), reason);
    if (!async) {
        computeSync();
        return;
    }

    /* this may replace a calculation that would have made a new graph, the old one is for other destinations then */
    rebuildGraph |= m_graphOutdated;
    m_graphOutdated = rebuildGraph;

    cancel();
    auto canceled = std::make_shared<std::atomic<bool>>(false);
    m_canceled = canceled;

    std::shared_ptr<const RouteGraph> existingGraph = rebuildGraph ? nullptr : graph();

    setStatus(rebuildGraph ? RouteStatus::BuildingGraph : RouteStatus::BuildingPath);

    m_pool.start([this, canceled, existingGraph, maps = m_mapset.maps(MapUse::Route), request = makeRequest()] {
        if (canceled->load(std::memory_order_relaxed)) return;

        std::shared_ptr<const RouteGraph> g = existingGraph;
        if (!g) {
            g = RouteGraph::build(maps, request, canceled.get());
            if (!g || canceled->load(std::memory_order_relaxed)) return;
        }

        RouteResult res = solve(*g, request, canceled.get());
        if (canceled->load(std::memory_order_relaxed)) return;

        // If solving against a reused graph failed because vehicle moved outside graph bounds, rebuild once
        if (res.status == RouteStatus::NotFound && existingGraph) {
            g = RouteGraph::build(maps, request, canceled.get());
            if (!g || canceled->load(std::memory_order_relaxed)) return;
            res = solve(*g, request, canceled.get());
            if (canceled->load(std::memory_order_relaxed)) return;
        }

        std::shared_ptr<const RouteLocator> route = prepare(std::move(res), g.get(), canceled.get());
        if (canceled->load(std::memory_order_relaxed)) return;
        QMetaObject::invokeMethod(
            this,
            [this, canceled, route = std::move(route), g = std::move(g)]() mutable {
                if (canceled->load(std::memory_order_relaxed)) return;
                if (m_canceled == canceled) m_canceled.reset();
                applyRoute(std::move(route), std::move(g));
            },
            Qt::QueuedConnection);
    });
}

std::shared_ptr<const RouteLocator> Router::prepare(
    RouteResult route, const RouteGraph *graph, const std::atomic<bool> *canceled) {
    route.number = ++m_lastNumber;
    route.maneuvers = find_maneuvers(route, graph, canceled);
    return std::make_shared<const RouteLocator>(std::make_shared<const RouteResult>(std::move(route)));
}

void Router::applyRoute(std::shared_ptr<const RouteLocator> locator, std::shared_ptr<const RouteGraph> newGraph) {
    const std::shared_ptr<const RouteResult> route = locator->route();
    m_graphOutdated = false;
    m_pending.reset();
    m_follower = RouteFollower(locator, m_start);
    /* the vehicle has moved during the calculation */
    const bool hasLeft = !route->segments.empty() && m_position && *m_position != m_start &&
                         m_follower.update(*m_position) == RouteFollower::State::Left;
    {
        std::lock_guard lock(m_mutex);
        /* the old ones are destroyed later, without the lock */
        m_graph.swap(newGraph);
        m_locator.swap(locator);
        m_progress = m_follower.progress();
        m_status = route->status;
    }
    emit statusChanged(route->status);
    /* Who gets a signal may set another destination or position right away. That was already told to everybody then,
     * and nobody may get the older one after it. */
    if (result() == route) emit routeChanged(route);
    const RouteState current = state();
    if (current.route != route || route->segments.empty()) return;
    /* it is shown until there is a better one, but the next maneuver may be far behind the vehicle */
    if (hasLeft && !m_pending && m_profile)
        triggerUpdate(Reason::LeftRoute, false, true);
    else
        emit progressChanged(current.progress);
}

void Router::applyEmptyRoute(RouteStatus status) {
    RouteResult empty;
    empty.pro = m_pro;
    empty.status = status;
    empty.waypoints = m_waypoints;
    applyRoute(prepare(std::move(empty), nullptr), nullptr);
}

std::shared_ptr<const RouteResult> Router::result() const {
    std::lock_guard lock(m_mutex);
    return m_locator->route();
}

RouteState Router::state() const {
    std::lock_guard lock(m_mutex);
    return {m_locator->route(), m_progress, m_status};
}

std::shared_ptr<const RouteGraph> Router::graph() const {
    std::lock_guard lock(m_mutex);
    return m_graph;
}

bool Router::contains(const ItemRef &item) const {
    std::lock_guard lock(m_mutex);
    return m_locator->isAhead(item, m_progress);
}

int Router::destinationReached() const {
    /* the current route may still end at the last destination that was reached */
    if (m_pending == Reason::Request) return 0;
    std::lock_guard lock(m_mutex);
    const std::vector<RouteSegment> &segments = m_locator->route()->segments;
    if (!m_position || m_waypoints.empty() || segments.empty()) return 0;

    // Find the last segment of leg 0 (next waypoint)
    const auto current = segments.begin() + static_cast<std::ptrdiff_t>(m_progress.segment);
    const auto nextLeg =
        std::partition_point(current, segments.end(), [](const RouteSegment &seg) { return seg.legIndex == 0; });
    /* the vehicle has passed it, but there was no position that was near enough */
    if (nextLeg == current) return 1;
    const RouteSegment &legEnd = *std::prev(nextLeg);
    if (legEnd.coords.empty()) return 0;

    if (m_position->street && legEnd.item.map && *m_position->street != legEnd.item) return 0;

    const Point2i dstProjected = legEnd.coords.back();
    if (map_distance(m_pro, m_position->point, dstProjected) > m_destinationDistance) return 0;

    return m_waypoints.size() > 1 ? 1 : 2;
}

int Router::destinationCount() const { return static_cast<int>(m_waypoints.size()); }

std::vector<RouteWaypoint> Router::destinations() const { return m_waypoints; }

QString Router::destinationDescription(int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= m_waypoints.size()) return {};
    return m_waypoints[index].description;
}

bool Router::hasPath() const {
    std::lock_guard lock(m_mutex);
    return !m_locator->route()->segments.empty();
}
