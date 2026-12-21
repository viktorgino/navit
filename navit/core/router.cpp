#include "core/router.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include <QMetaObject>

#include "core/geometry.h"
#include "core/indexed_heap.h"
#include "core/logging.h"
#include "core/tracking.h"

extern "C" {
#include "attr.h"
#include "item.h"
#include "map.h"
}

namespace {

constexpr int kInf = std::numeric_limits<int>::max() / 4;
constexpr double kOffRouteThresholdMeters = 50.0;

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
    const std::vector<Point2i> &points, const VehicleProfile &profile) {
    std::vector<std::pair<int, CoordRect>> areas;
    if (points.empty()) return areas;

    CoordRect bounds = CoordRect::at(points.front());
    for (std::size_t i = 1; i < points.size(); ++i) bounds.extend(points[i]);
    const int span = std::max(bounds.width(), bounds.height());

    for (const DepthRule &rule : parseRouteDepth(profile.route_depth)) {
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
    struct map *map;
    int idHi;
    int idLo;
    int offset;

    bool operator==(const EdgeKey &) const = default;
};

struct EdgeKeyHash {
    std::size_t operator()(const EdgeKey &k) const noexcept {
        std::size_t h = std::hash<uint32_t>{}(k.startNode);
        h ^= std::hash<uint32_t>{}(k.endNode) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<void *>{}(k.map) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(k.idHi) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(k.idLo) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(k.offset) + 0x9e3779b9 + (h << 6) + (h >> 2);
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

int computeSegmentTime(int lenMeters, int speedKmh, int delayTenths) {
    if (speedKmh <= 0) return kInf;
    const int t = static_cast<int>((static_cast<int64_t>(lenMeters) * 36) / speedKmh) + delayTenths;
    return t > 0 ? t : 1;
}

int computeEdgeCost(
    const VehicleProfile &profile, const RouteGraph::EdgeData &edge, int lenMeters, int dir,
    const PenaltyIndex &penalties) {
    if (!profile.allows(edge.flags, dir > 0)) return kInf;
    const RouteTrafficPenalty *pen = penalties.find(edge.item, dir);
    const int speed = Router::segmentWeightSpeed(profile, edge, pen);
    if (speed <= 0) return kInf;
    int cost = computeSegmentTime(lenMeters, speed, pen ? pen->delay : 0);
    if (edge.flags & AF_THROUGH_TRAFFIC_LIMIT) cost += profile.through_traffic_penalty;
    return cost;
}

int computeEdgeEta(
    const VehicleProfile &profile, const RouteGraph::EdgeData &edge, int lenMeters, int dir,
    const PenaltyIndex &penalties) {
    const RouteTrafficPenalty *pen = penalties.find(edge.item, dir);
    const int speed = Router::segmentEtaSpeed(profile, edge, pen);
    if (speed <= 0) return kInf;
    return computeSegmentTime(lenMeters, speed, pen ? pen->delay : 0);
}

std::optional<SnappedEndpoint> snapPointToGraph(
    const RouteGraph &graph, Point2i target, const VehicleProfile &profile, const PenaltyIndex &penalties,
    const std::optional<ItemRef> &preferredItem = std::nullopt) {
    std::optional<SnappedEndpoint> best;
    int bestDistSq = std::numeric_limits<int>::max();

    const auto considerEdge = [&](uint32_t eIdx) {
        const RouteGraph::EdgeData &edge = graph.edges[eIdx];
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

std::vector<PointList> buildGeometryFromSegments(const std::vector<RouteSegment> &segments) {
    std::vector<PointList> geom;
    for (const RouteSegment &seg : segments) {
        if (seg.coords.empty()) continue;
        if (geom.empty() || geom.back().back() != seg.coords.front()) geom.push_back({seg.coords.front()});
        for (const Point2i &p : seg.coords) {
            if (geom.back().back() != p) geom.back().push_back(p);
        }
    }
    std::erase_if(geom, [](const PointList &p) { return p.size() < 2; });
    return geom;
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
    int legIndex, const VehicleProfile &profile, const PenaltyIndex &penalties, int maxWeightSpeed,
    const std::atomic<bool> *canceled) {
    LegSolution sol;
    const RouteGraph::EdgeData &startEdge = graph.edges[startEp.edgeIdx];
    const RouteGraph::EdgeData &dstEdge = graph.edges[dstEp.edgeIdx];

    int bestTotalCost = kInf;
    bool bestIsDirect = false;
    int bestDirectDir = 1;

    // Candidate 0: direct movement along the same edge without leaving it
    if (startEp.edgeIdx == dstEp.edgeIdx) {
        if (dstEp.lenFromStart >= startEp.lenFromStart) {
            const int len = dstEp.lenFromStart - startEp.lenFromStart;
            int cost = computeEdgeCost(profile, startEdge, len, 1, penalties);
            if (cost < kInf && startStreetDir == -1) cost += profile.turn_around_penalty;
            if (cost < bestTotalCost) {
                bestTotalCost = cost;
                bestIsDirect = true;
                bestDirectDir = 1;
            }
        }
        if (startEp.lenFromStart >= dstEp.lenFromStart) {
            const int len = startEp.lenFromStart - dstEp.lenFromStart;
            int cost = computeEdgeCost(profile, startEdge, len, -1, penalties);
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
        int cost = computeEdgeCost(profile, startEdge, len, dir, penalties);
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
    const int dstCostFromStart = computeEdgeCost(profile, dstEdge, dstEp.lenFromStart, 1, penalties);
    const int dstCostFromEnd = computeEdgeCost(profile, dstEdge, dstEp.lenToEnd, -1, penalties);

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
            const int w = computeEdgeCost(profile, edge, edge.length, he.dir, penalties);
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
        seg.routeCost = computeEdgeCost(profile, edge, len, dir, penalties);
        seg.duration = computeEdgeEta(profile, edge, len, dir, penalties);
        seg.speedLimit = edge.maxspeed;
        seg.flags = edge.flags;
        seg.direction = dir;
        seg.legIndex = legIndex;
        seg.edgeIdx = edgeIdx;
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

// ---- RouteGraph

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
    const std::vector<Map> &maps, const std::vector<Point2i> &points, projection pro, const VehicleProfile &profile,
    const std::atomic<bool> *canceled) {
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

    const auto areas = computeQueryAreas(points, profile);
    for (const auto &[order, area] : areas) {
        if (canceled && canceled->load(std::memory_order_relaxed)) return nullptr;

        for (const Map &m : maps) {
            if (canceled && canceled->load(std::memory_order_relaxed)) return nullptr;
            const projection mapPro = m.projection();
            const CoordRect mapArea = mapPro == pro ? area : convert_area(area, pro, mapPro);

            struct map_selection sel{};
            sel.u.c_rect = mapArea.toMap();
            sel.order = order;
            sel.range.min = route_item_first;
            sel.range.max = route_item_last;

            struct map_rect *mr = map_rect_new(m.handle(), &sel);
            if (!mr) continue;

            std::vector<struct coord> rawCoords;
            std::vector<bool> isNodeFlags;

            uint32_t itemCounter = 0;
            while (struct item *item = map_rect_get_item(mr)) {
                if ((++itemCounter & 255u) == 0 && canceled && canceled->load(std::memory_order_relaxed)) {
                    map_rect_destroy(mr);
                    return nullptr;
                }
                if (item == &busy_item) continue;

                // Turn restrictions (3-node items: from -> via -> to)
                if (item->type == type_street_turn_restriction_no || item->type == type_street_turn_restriction_only) {
                    struct coord c[5];
                    item_coord_rewind(item);
                    const int count = item_coord_get(item, c, 5);
                    if (count == 3) {
                        const auto cvt = [&](const struct coord &pt) {
                            return mapPro == pro ? to_point2i(pt) : convert_projection(to_point2i(pt), mapPro, pro);
                        };
                        const uint32_t n0 = getOrAddNode(cvt(c[0]));
                        const uint32_t n1 = getOrAddNode(cvt(c[1]));
                        const uint32_t n2 = getOrAddNode(cvt(c[2]));
                        rawRestrictions.emplace_back(n0, n1, n2, item->type == type_street_turn_restriction_only);
                    }
                    continue;
                }

                // Routable street check
                if (!profile.road(item->type)) continue;

                int flags = AF_ALL;
                if (const int *defFlags = item_get_default_flags(item->type)) flags = *defFlags;
                struct attr attr{};
                item_attr_rewind(item);
                if (item_attr_get(item, attr_flags, &attr)) flags = static_cast<int>(attr.u.num);
                const bool segmented = (flags & AF_SEGMENTED) != 0;

                int maxspeed = -1;
                if (flags & AF_SPEED_LIMIT) {
                    item_attr_rewind(item);
                    if (item_attr_get(item, attr_maxspeed, &attr)) maxspeed = static_cast<int>(attr.u.num);
                }

                int dangerousGoods = 0;
                if (flags & AF_DANGEROUS_GOODS) {
                    item_attr_rewind(item);
                    if (item_attr_get(item, attr_vehicle_dangerous_goods, &attr))
                        dangerousGoods = static_cast<int>(attr.u.num);
                    else
                        flags &= ~AF_DANGEROUS_GOODS;
                }

                std::optional<SizeWeightLimit> sizeWeight;
                if (flags & AF_SIZE_OR_WEIGHT_LIMIT) {
                    SizeWeightLimit sw;
                    item_attr_rewind(item);
                    if (item_attr_get(item, attr_vehicle_width, &attr)) sw.width = static_cast<int>(attr.u.num);
                    item_attr_rewind(item);
                    if (item_attr_get(item, attr_vehicle_height, &attr)) sw.height = static_cast<int>(attr.u.num);
                    item_attr_rewind(item);
                    if (item_attr_get(item, attr_vehicle_length, &attr)) sw.length = static_cast<int>(attr.u.num);
                    item_attr_rewind(item);
                    if (item_attr_get(item, attr_vehicle_weight, &attr)) sw.weight = static_cast<int>(attr.u.num);
                    item_attr_rewind(item);
                    if (item_attr_get(item, attr_vehicle_axle_weight, &attr))
                        sw.axleWeight = static_cast<int>(attr.u.num);
                    sizeWeight = sw;
                }

                // Read coordinates (preserving item_coord_is_node for AF_SEGMENTED streets)
                rawCoords.clear();
                isNodeFlags.clear();
                item_coord_rewind(item);
                if (!segmented) {
                    struct coord buf[128];
                    while (true) {
                        const int n = item_coord_get(item, buf, 128);
                        if (n <= 0) break;
                        rawCoords.insert(rawCoords.end(), buf, buf + n);
                        if (n < 128) break;
                    }
                }
                else {
                    struct coord c{};
                    while (true) {
                        const bool isNode = item_coord_is_node(item) != 0;
                        if (item_coord_get(item, &c, 1) <= 0) break;
                        rawCoords.push_back(c);
                        isNodeFlags.push_back(isNode);
                    }
                }

                if (rawCoords.size() < 2) continue;

                const auto toPro = [&](const struct coord &c) {
                    return mapPro == pro ? to_point2i(c) : convert_projection(to_point2i(c), mapPro, pro);
                };

                const auto emitEdge = [&](std::size_t segStart, std::size_t segEnd, int offset) {
                    const Point2i pStart = toPro(rawCoords[segStart]);
                    const Point2i pEnd = toPro(rawCoords[segEnd]);
                    const uint32_t sNode = getOrAddNode(pStart);
                    const uint32_t eNode = getOrAddNode(pEnd);

                    const EdgeKey key{sNode, eNode, item->map, item->id_hi, item->id_lo, offset};
                    if (!seenEdges.insert(key).second) return;

                    const auto coordOffset = static_cast<uint32_t>(graph->coordPool.size());
                    double len = 0.0;
                    Point2i prev = pStart;
                    graph->coordPool.push_back(pStart);
                    for (std::size_t i = segStart + 1; i <= segEnd; ++i) {
                        const Point2i cur = toPro(rawCoords[i]);
                        len += map_distance(pro, prev, cur);
                        graph->coordPool.push_back(cur);
                        prev = cur;
                    }

                    EdgeData ed;
                    ed.item = {item->type, item->id_hi, item->id_lo, item->map};
                    ed.startNode = sNode;
                    ed.endNode = eNode;
                    ed.length = static_cast<int>(len);
                    ed.flags = flags;
                    ed.maxspeed = maxspeed;
                    ed.dangerousGoods = dangerousGoods;
                    ed.offset = offset;
                    ed.sizeWeight = sizeWeight;
                    ed.coordOffset = coordOffset;
                    ed.coordCount = static_cast<uint32_t>(segEnd - segStart + 1);
                    graph->edges.push_back(ed);
                };

                if (!segmented) {
                    emitEdge(0, rawCoords.size() - 1, 1);
                }
                else {
                    std::size_t segStart = 0;
                    int offset = 1;
                    for (std::size_t i = 1; i + 1 < rawCoords.size(); ++i) {
                        if (isNodeFlags[i]) {
                            emitEdge(segStart, i, offset++);
                            segStart = i;
                        }
                    }
                    emitEdge(segStart, rawCoords.size() - 1, offset);
                }
            }
            map_rect_destroy(mr);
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

RouteResult Router::solve(
    const RouteGraph &graph, Point2i startPos, std::optional<ItemRef> startItem, int startStreetDirection,
    const std::vector<RouteWaypoint> &waypoints, const VehicleProfile &profile,
    const std::vector<RouteTrafficPenalty> &penalties, const std::atomic<bool> *canceled) {
    RouteResult res;
    res.pro = graph.pro;
    res.startPos = startPos;
    res.waypoints = waypoints;

    if (waypoints.empty()) {
        res.status = RouteStatus::NoDestination;
        return res;
    }

    // Off-road direct mode
    if (profile.mode == route_mode_offroad) {
        Point2i cur = startPos;
        int speed = 5;
        for (const auto &[type, rp] : profile.roads) speed = std::max(speed, rp.speed);
        for (std::size_t i = 0; i < waypoints.size(); ++i) {
            const Point2i dst = waypoints[i].pro == graph.pro
                                    ? waypoints[i].point
                                    : convert_projection(waypoints[i].point, waypoints[i].pro, graph.pro);
            const int len = static_cast<int>(map_distance(graph.pro, cur, dst));
            const int dur = computeSegmentTime(len, speed, 0);
            RouteSegment seg;
            seg.coords = {cur, dst};
            seg.length = len;
            seg.duration = dur;
            seg.routeCost = dur;
            seg.legIndex = static_cast<int>(i);
            res.totalDistance += len;
            res.totalTime += dur;
            res.segments.push_back(std::move(seg));
            cur = dst;
        }
        res.geometry = buildGeometryFromSegments(res.segments);
        res.status = RouteStatus::DoneNew;
        return res;
    }

    if (graph.edges.empty()) {
        res.status = RouteStatus::NotFound;
        return res;
    }

    const PenaltyIndex penaltyIndex(penalties);
    int maxWeightSpeed = 0;
    for (const auto &[type, rp] : profile.roads) maxWeightSpeed = std::max(maxWeightSpeed, rp.route_weight);

    std::optional<SnappedEndpoint> curEp = snapPointToGraph(graph, startPos, profile, penaltyIndex, startItem);
    if (!curEp) {
        res.status = RouteStatus::NotFound;
        return res;
    }

    int curDir = startStreetDirection;
    for (std::size_t legIdx = 0; legIdx < waypoints.size(); ++legIdx) {
        if (canceled && canceled->load(std::memory_order_relaxed)) return res;

        const Point2i dstPt = waypoints[legIdx].pro == graph.pro
                                  ? waypoints[legIdx].point
                                  : convert_projection(waypoints[legIdx].point, waypoints[legIdx].pro, graph.pro);
        const std::optional<SnappedEndpoint> dstEp = snapPointToGraph(graph, dstPt, profile, penaltyIndex);
        if (!dstEp) {
            res.segments.clear();
            res.totalDistance = 0;
            res.totalTime = 0;
            res.status = RouteStatus::NotFound;
            return res;
        }

        LegSolution leg = solveLeg(
            graph, *curEp, curDir, *dstEp, static_cast<int>(legIdx), profile, penaltyIndex, maxWeightSpeed, canceled);
        if (canceled && canceled->load(std::memory_order_relaxed)) return res;
        if (!leg.found) {
            res.segments.clear();
            res.totalDistance = 0;
            res.totalTime = 0;
            res.status = RouteStatus::NotFound;
            return res;
        }
        if (legIdx == 0) res.startReverse = leg.startReverse;

        for (RouteSegment &seg : leg.segments) {
            res.totalDistance += seg.length;
            res.totalTime += seg.duration;
            res.segments.push_back(std::move(seg));
        }
        curEp = dstEp;
        curDir = leg.endStreetDirection;
    }

    res.geometry = buildGeometryFromSegments(res.segments);
    res.status = RouteStatus::DoneNew;
    return res;
}

// ---- Router instance methods

Router::Router(int destinationDistance, QObject *parent) : QObject(parent), m_destinationDistance(destinationDistance) {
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
    if (!m_waypoints.empty() && m_start.valid) triggerUpdate(true, true);
}

void Router::setProjection(projection pro) {
    if (m_pro == pro) return;
    m_pro = pro;
    {
        std::lock_guard lock(m_mutex);
        m_graph.reset();
    }
    if (!m_waypoints.empty() && m_start.valid) triggerUpdate(true, true);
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
    if (!m_waypoints.empty() && m_start.valid && m_profile) triggerUpdate(true, true);
}

void Router::setTrafficPenalties(std::vector<RouteTrafficPenalty> penalties, bool async) {
    if (penalties == m_penalties) return;
    m_penalties = std::move(penalties);
    if (!m_waypoints.empty() && m_start.valid && m_profile) triggerUpdate(false, async);
}

void Router::clearTrafficPenalties(bool async) {
    if (m_penalties.empty()) return;
    m_penalties.clear();
    if (!m_waypoints.empty() && m_start.valid && m_profile) triggerUpdate(false, async);
}

void Router::setPosition(Point2i pos, projection pro, bool async) {
    const Point2i p = pro == m_pro ? pos : convert_projection(pos, pro, m_pro);
    m_start = {true, p, std::nullopt, 0};
    if (m_waypoints.empty() || !m_profile) return;
    if (tryIncrementalUpdate()) return;
    const bool needGraph = !hasGraph();
    triggerUpdate(needGraph, async);
}

void Router::setPositionFromTracking(const TrackingUpdate &update, bool async) {
    const Point2i p =
        update.pro == m_pro ? update.snappedMapCoord : convert_projection(update.snappedMapCoord, update.pro, m_pro);
    m_start = {true, p, update.matchedItem, update.streetDirection};
    if (m_waypoints.empty() || !m_profile) return;
    if (tryIncrementalUpdate()) return;
    const bool needGraph = !hasGraph();
    triggerUpdate(needGraph, async);
}

void Router::setDestinations(std::vector<RouteWaypoint> waypoints, bool async) {
    m_waypoints = std::move(waypoints);
    cancel();
    if (m_waypoints.empty()) {
        RouteResult empty;
        empty.pro = m_pro;
        empty.status = RouteStatus::NoDestination;
        applyResult(std::move(empty), nullptr);
        return;
    }
    if (!m_start.valid || !m_profile) {
        RouteResult waiting;
        waiting.pro = m_pro;
        waiting.waypoints = m_waypoints;
        waiting.status = RouteStatus::DestinationSet;
        applyResult(std::move(waiting), nullptr);
        return;
    }
    triggerUpdate(true, async);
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

bool Router::tryIncrementalUpdate() {
    std::shared_ptr<const RouteGraph> g;
    RouteResult prev;
    {
        std::lock_guard lock(m_mutex);
        if (m_result.segments.empty() ||
            (m_result.status != RouteStatus::DoneNew && m_result.status != RouteStatus::DoneIncremental))
            return false;
        g = m_graph;
        prev = m_result;
    }

    // Find which segment of the current route best matches the new vehicle position
    std::optional<std::size_t> matchedSeg;
    ClosestPoint matchedCp{};
    double bestDist = kOffRouteThresholdMeters;

    for (std::size_t i = 0; i < prev.segments.size(); ++i) {
        const RouteSegment &seg = prev.segments[i];
        if (m_start.item && seg.item != *m_start.item) continue;
        const std::optional<ClosestPoint> cp = closest_point(seg.coords, m_start.pos);
        if (!cp) continue;
        const double d = map_distance(m_pro, m_start.pos, cp->point);
        if (d < bestDist) {
            bestDist = d;
            matchedSeg = i;
            matchedCp = *cp;
        }
    }

    if (!matchedSeg) return false;

    // Trim traversed prefix from the matched segment onward
    RouteSegment first = prev.segments[*matchedSeg];
    // If vehicle is moving opposite to this segment and turn-around is needed, re-solve instead
    if (m_start.streetDirection != 0 && m_start.streetDirection != first.direction) return false;

    PointList trimmed;
    trimmed.push_back(matchedCp.point);
    for (std::size_t i = static_cast<std::size_t>(matchedCp.segment) + 1; i < first.coords.size(); ++i) {
        if (trimmed.back() != first.coords[i]) trimmed.push_back(first.coords[i]);
    }
    if (trimmed.size() == 1) trimmed.push_back(matchedCp.point);

    const int newLen = static_cast<int>(polyline_length(m_pro, trimmed));
    if (g && first.edgeIdx < g->edges.size() && m_profile) {
        const RouteGraph::EdgeData &ed = g->edges[first.edgeIdx];
        const PenaltyIndex penalties(m_penalties);
        first.duration = computeEdgeEta(*m_profile, ed, newLen, first.direction, penalties);
        first.routeCost = computeEdgeCost(*m_profile, ed, newLen, first.direction, penalties);
    }
    else if (first.length > 0) {
        first.duration = std::max(1, static_cast<int>((static_cast<int64_t>(first.duration) * newLen) / first.length));
    }
    first.length = newLen;
    first.coords = std::move(trimmed);

    RouteResult updated;
    updated.pro = prev.pro;
    updated.startPos = m_start.pos;
    updated.startReverse = false;
    updated.waypoints = prev.waypoints;
    updated.status = RouteStatus::DoneIncremental;
    updated.segments.reserve(prev.segments.size() - *matchedSeg);
    updated.segments.push_back(std::move(first));
    for (std::size_t i = *matchedSeg + 1; i < prev.segments.size(); ++i) updated.segments.push_back(prev.segments[i]);
    for (const RouteSegment &s : updated.segments) {
        updated.totalDistance += s.length;
        updated.totalTime += s.duration;
    }
    updated.geometry = buildGeometryFromSegments(updated.segments);

    applyResult(std::move(updated), g);
    return true;
}

RouteResult Router::computeSync() {
    cancel();
    if (m_waypoints.empty()) {
        RouteResult empty;
        empty.pro = m_pro;
        empty.status = RouteStatus::NoDestination;
        applyResult(empty, nullptr);
        return empty;
    }
    if (!m_start.valid || !m_profile) {
        RouteResult waiting;
        waiting.pro = m_pro;
        waiting.waypoints = m_waypoints;
        waiting.status = RouteStatus::DestinationSet;
        applyResult(waiting, nullptr);
        return waiting;
    }

    std::vector<Point2i> queryPts;
    queryPts.reserve(1 + m_waypoints.size());
    queryPts.push_back(m_start.pos);
    for (const RouteWaypoint &wp : m_waypoints) {
        queryPts.push_back(wp.pro == m_pro ? wp.point : convert_projection(wp.point, wp.pro, m_pro));
    }

    const std::vector<Map> maps = m_mapset.files(MapUse::Route);
    std::shared_ptr<RouteGraph> g = RouteGraph::build(maps, queryPts, m_pro, *m_profile, nullptr);
    RouteResult res;
    if (g) {
        res = solve(
            *g, m_start.pos, m_start.item, m_start.streetDirection, m_waypoints, *m_profile, m_penalties, nullptr);
    }
    else {
        res.status = RouteStatus::NotFound;
        res.pro = m_pro;
        res.waypoints = m_waypoints;
    }
    applyResult(res, g);
    return res;
}

void Router::triggerUpdate(bool rebuildGraph, bool async) {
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

    const std::vector<Map> maps = m_mapset.files(MapUse::Route);
    const VehicleProfile profile = *m_profile;
    const projection pro = m_pro;
    const StartState start = m_start;
    const std::vector<RouteWaypoint> waypoints = m_waypoints;
    const std::vector<RouteTrafficPenalty> penalties = m_penalties;
    std::shared_ptr<const RouteGraph> existingGraph = rebuildGraph ? nullptr : graph();

    {
        std::lock_guard lock(m_mutex);
        m_result.status = rebuildGraph ? RouteStatus::BuildingGraph : RouteStatus::BuildingPath;
        m_result.waypoints = waypoints;
    }
    emit statusChanged(rebuildGraph ? RouteStatus::BuildingGraph : RouteStatus::BuildingPath);

    m_pool.start([this, canceled, maps, profile, pro, start, waypoints, penalties, existingGraph] {
        if (canceled->load(std::memory_order_relaxed)) return;

        std::shared_ptr<const RouteGraph> g = existingGraph;
        if (!g) {
            std::vector<Point2i> queryPts;
            queryPts.reserve(1 + waypoints.size());
            queryPts.push_back(start.pos);
            for (const RouteWaypoint &wp : waypoints) {
                queryPts.push_back(wp.pro == pro ? wp.point : convert_projection(wp.point, wp.pro, pro));
            }
            g = RouteGraph::build(maps, queryPts, pro, profile, canceled.get());
            if (!g || canceled->load(std::memory_order_relaxed)) return;
        }

        RouteResult res =
            solve(*g, start.pos, start.item, start.streetDirection, waypoints, profile, penalties, canceled.get());
        if (canceled->load(std::memory_order_relaxed)) return;

        // If solving against a reused graph failed because vehicle moved outside graph bounds, rebuild once
        if (res.status == RouteStatus::NotFound && existingGraph) {
            std::vector<Point2i> queryPts;
            queryPts.reserve(1 + waypoints.size());
            queryPts.push_back(start.pos);
            for (const RouteWaypoint &wp : waypoints) {
                queryPts.push_back(wp.pro == pro ? wp.point : convert_projection(wp.point, wp.pro, pro));
            }
            g = RouteGraph::build(maps, queryPts, pro, profile, canceled.get());
            if (!g || canceled->load(std::memory_order_relaxed)) return;
            res =
                solve(*g, start.pos, start.item, start.streetDirection, waypoints, profile, penalties, canceled.get());
            if (canceled->load(std::memory_order_relaxed)) return;
        }

        QMetaObject::invokeMethod(
            this,
            [this, canceled, res = std::move(res), g = std::move(g)]() mutable {
                if (canceled->load(std::memory_order_relaxed)) return;
                if (m_canceled == canceled) m_canceled.reset();
                applyResult(std::move(res), std::move(g));
            },
            Qt::QueuedConnection);
    });
}

void Router::applyResult(RouteResult res, std::shared_ptr<const RouteGraph> newGraph) {
    const RouteStatus status = res.status;
    m_graphOutdated = false;
    {
        std::lock_guard lock(m_mutex);
        m_graph = std::move(newGraph);
        m_result = std::move(res);
        rebuildItemSetLocked();
    }
    emit statusChanged(status);
    emit routeUpdated(result());
}

void Router::rebuildItemSetLocked() {
    m_routeItems.clear();
    for (const RouteSegment &seg : m_result.segments) {
        if (seg.item.map) m_routeItems.insert(seg.item);
    }
}

RouteResult Router::result() const {
    std::lock_guard lock(m_mutex);
    return m_result;
}

std::shared_ptr<const RouteGraph> Router::graph() const {
    std::lock_guard lock(m_mutex);
    return m_graph;
}

bool Router::contains(const ItemRef &item) const {
    std::lock_guard lock(m_mutex);
    return m_routeItems.contains(item);
}

int Router::destinationReached() const {
    std::lock_guard lock(m_mutex);
    if (!m_start.valid || m_waypoints.empty() || m_result.segments.empty()) return 0;

    // Find the last segment of leg 0 (next waypoint)
    const RouteSegment *legEndSeg = nullptr;
    for (const RouteSegment &seg : m_result.segments) {
        if (seg.legIndex == 0)
            legEndSeg = &seg;
        else
            break;
    }
    if (!legEndSeg || legEndSeg->coords.empty()) return 0;

    if (m_start.item && legEndSeg->item.map && *m_start.item != legEndSeg->item) return 0;

    const Point2i dstProjected = legEndSeg->coords.back();
    if (map_distance(m_pro, m_start.pos, dstProjected) > m_destinationDistance) return 0;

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
    return !m_result.segments.empty();
}
