#include "core/route_alternatives.h"

#include <algorithm>
#include <utility>

namespace {

/** How much more a street costs in percent for each route that uses it. The next route leaves the known ones where the
 * other way costs less than this. */
constexpr int kUsed = 40;
/** What it costs to leave a known route or to come back to it, as a part of the cost of the best route. Without this,
 * the next route would leave the road at each exit and use the streets beside it. */
constexpr int kLeaving = 100;

uint64_t place(int leg, uint32_t node) { return (static_cast<uint64_t>(static_cast<uint32_t>(leg)) << 32) | node; }

/** The node that a segment of a route leads to. The last one of a leg ends before it. */
uint32_t end_node(const RouteGraph &graph, uint32_t edge, int direction) {
    return direction > 0 ? graph.edges[edge].endNode : graph.edges[edge].startNode;
}

bool is_last_of_leg(const std::vector<RouteSegment> &segments, std::size_t i) {
    return i + 1 == segments.size() || segments[i + 1].legIndex != segments[i].legIndex;
}

}  // namespace

RouteAlternatives::RouteAlternatives(
    std::shared_ptr<RouteSolver> solver, const RouteSolver::Solution &first, bool isBest)
    : m_solver(std::move(solver)), m_isBest(isBest) {
    m_known.push_back(describe(first));
}

RouteAlternatives::Known RouteAlternatives::describe(const RouteSolver::Solution &solution) const {
    const std::vector<RouteSegment> &segments = solution.route.segments;
    Known ret;
    ret.length = solution.route.totalDistance;
    ret.time = solution.route.totalTime;
    ret.cost = solution.route.cost;
    ret.roads = solution.route.roadLengths;
    int64_t cost = 0;
    for (std::size_t i = 0; i < solution.edges.size(); ++i) {
        const uint32_t edge = solution.edges[i];
        ret.edges.insert(edge);
        cost += segments[i].routeCost;
        if (is_last_of_leg(segments, i))
            ret.legs.push_back(std::exchange(cost, 0));
        else
            ret.places.emplace(
                place(segments[i].legIndex, end_node(m_solver->graph(), edge, segments[i].direction)), cost);
    }
    return ret;
}

void RouteAlternatives::makeExpensive(const std::unordered_set<uint32_t> &edges) {
    const RouteGraph &graph = m_solver->graph();
    m_extra.resize(graph.edges.size());
    for (const uint32_t edge : edges) {
        m_extra[edge].percent += kUsed;
        m_extra[edge].fixed = 0;
    }
    const int leaving = static_cast<int>(m_known.front().cost / kLeaving);
    for (const uint32_t edge : edges) {
        for (const uint32_t node : {graph.edges[edge].startNode, graph.edges[edge].endNode}) {
            for (uint32_t i = graph.edgeOffsets[node]; i < graph.edgeOffsets[node + 1]; ++i) {
                RouteSolver::ExtraCost &next = m_extra[graph.halfEdges[i].edgeIdx];
                if (next.percent == 0) next.fixed = leaving;
            }
        }
    }
}

/** Whether a route leaves another one for a part that is much worse than what it replaces, or for a loop */
bool RouteAlternatives::hasDetour(const RouteSolver::Solution &solution, const Known &route, const Known &other) const {
    const std::vector<RouteSegment> &segments = solution.route.segments;
    /* a short one doesn't matter on a long way */
    const int64_t allowed = m_known.front().cost / kLeaving;
    /* where both routes have been last, as the cost from the start of the leg */
    int64_t cost = 0, last = 0, lastOther = 0;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const int leg = segments[i].legIndex;
        cost += segments[i].routeCost;
        std::optional<int64_t> otherCost;
        const bool isLast = is_last_of_leg(segments, i);
        if (isLast) {
            otherCost = other.legs[leg];
        }
        else if (const auto it = other.places.find(
                     place(leg, end_node(m_solver->graph(), solution.edges[i], segments[i].direction)));
                 it != other.places.end()) {
            otherCost = it->second;
        }
        if (!otherCost) continue;
        const int64_t part = cost - last, replaced = std::max<int64_t>(*otherCost - lastOther, 0);
        if (part * 100 > replaced * (100 + max_detour) && part - replaced > allowed) return true;
        last = isLast ? 0 : cost;
        lastOther = isLast ? 0 : *otherCost;
        if (isLast) cost = 0;
    }
    return false;
}

bool RouteAlternatives::isUseful(const RouteSolver::Solution &solution, const Known &route) const {
    const Known &best = *std::ranges::min_element(m_known, {}, &Known::cost);
    if (int64_t{route.time} * 100 > int64_t{best.time} * (100 + max_longer)) return false;
    if (route.cost * 100 > best.cost * (100 + max_longer)) return false;
    for (const RoadKind kind : all_road_kinds) {
        if (m_solver->request().options.avoid.testFlag(kind) &&
            int64_t{route.roads[kind]} * 100 > int64_t{best.roads[kind]} * (100 + max_longer))
            return false;
    }

    return std::ranges::all_of(m_known, [&](const Known &other) {
        int64_t shared = 0;
        for (std::size_t i = 0; i < solution.edges.size(); ++i) {
            if (other.edges.contains(solution.edges[i])) shared += solution.route.segments[i].length;
        }
        return shared * 100 < int64_t{std::min(route.length, other.length)} * max_shared &&
               !hasDetour(solution, route, other);
    });
}

std::optional<RouteResult> RouteAlternatives::next(const std::atomic<bool> *canceled) {
    /* there are no streets on the route if the vehicle drives cross-country */
    if (m_known.front().edges.empty()) return std::nullopt;
    if (m_isBest && m_extra.empty()) makeExpensive(m_known.front().edges);
    while (m_attempts < max_attempts) {
        ++m_attempts;
        RouteSolver::Solution solution = m_solver->solve(canceled, m_extra);
        if (canceled && canceled->load(std::memory_order_relaxed)) return std::nullopt;
        if (solution.route.status != RouteStatus::Done) return std::nullopt;

        Known route = describe(solution);
        const bool useful = isUseful(solution, route);
        if (m_extra.empty()) makeExpensive(m_known.front().edges);
        makeExpensive(route.edges);
        if (!useful) continue;
        m_known.push_back(std::move(route));
        return std::move(solution.route);
    }
    return std::nullopt;
}

std::vector<RouteSolver::ExtraCost> RouteAlternatives::stayOn(
    const RouteResult &route, const RouteGraph &graph, int percent) {
    std::unordered_set<ItemRef, ItemRefHash> streets;
    for (const RouteSegment &segment : route.segments) streets.insert(segment.item);
    std::vector<RouteSolver::ExtraCost> ret(graph.edges.size());
    for (std::size_t i = 0; i < ret.size(); ++i) {
        if (!streets.contains(graph.edges[i].item)) ret[i].percent = percent;
    }
    return ret;
}
